#!/usr/bin/env python3
"""Render bench of the WebGL demo: encode an image, render it with the real
shader of docs/WebGL_Quad.html in headless Chrome, and compare.

    tools/render_check.py docs/sprout.svg
    tools/render_check.py REF.png OTHER.svg --factor 2
    tools/render_check.py REF.png --textures docs/patrick_star-   (no encoding)

The first image is the reference (SVG rasterized by Chrome, or PNG). The
WebGL frame is compared to it, and to every other image given (another
rendering of the same subject, e.g. the SVG of a PNG reference). Transparent
pixels are a coverage of --background (white by default): the encoder gets
it, and the references are composited over it.

Writes in --out (default build/render_check/<name>): reference.png, webgl.png,
holes.png, diff_*.png, layer-N.png, report.txt and report.html (side by side,
synchronized zoom).

Exit codes: 0 ok, 1 check failed (orientation, colour order, --min-db),
2 setup error (missing Chrome, CDFTester, unreadable image).
Needs: Python 3 with Pillow and NumPy, Google Chrome or Chromium, and a built
CDFTester (cmake --build build) unless --textures is given.
"""
import argparse
import base64
import functools
import html
import io
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer

import numpy as np
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PAGE = 'docs/WebGL_Quad.html'
CHROMES = ['google-chrome', 'google-chrome-stable', 'chromium', 'chromium-browser', 'chrome']


class SetupError(Exception):
    pass


def find_chrome(explicit):
    for name in ([explicit] if explicit else CHROMES):
        path = shutil.which(name)
        if path:
            return path
    raise SetupError('Chrome or Chromium not found (use --chrome PATH)')


def chrome(chrome_path, profile, args):
    # SwiftShader: software WebGL, same pixels on every machine, no GPU needed.
    cmd = [chrome_path, '--headless=new', '--no-sandbox', '--no-first-run',
           '--user-data-dir=' + profile, '--hide-scrollbars',
           '--force-device-scale-factor=1', '--use-angle=swiftshader',
           '--enable-unsafe-swiftshader', '--force-color-profile=srgb'] + args
    proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=120)
    return proc.stdout.decode('utf-8', 'replace')


def rasterize_svg(chrome_path, profile, svg, size, dest):
    # Stretched to the square like the SVG panel of the demo page (img with
    # object-fit: fill): an SVG that is not square, or has no viewBox, is not
    # drawn at its own size in the corner of the window.
    page = dest + '.html'
    with open(page, 'w') as f:
        f.write('<!DOCTYPE html><html><body style="margin: 0; background: transparent">'
                '<img src="%s" style="display: block; width: %dpx; height: %dpx; object-fit: fill">'
                '</body></html>' % (html.escape('file://' + os.path.abspath(svg)), size, size))
    chrome(chrome_path, profile, ['--window-size=%d,%d' % (size, size),
                                  '--default-background-color=00000000',
                                  '--screenshot=' + dest, 'file://' + page])
    if not os.path.exists(dest):
        raise SetupError('Chrome did not rasterize ' + svg)
    return Image.open(dest).convert('RGBA')


def load_image(chrome_path, profile, path, size, work):
    if not os.path.exists(path):
        raise SetupError('cannot open ' + path)
    if path.lower().endswith('.svg'):
        dest = os.path.join(work, os.path.basename(path) + '.png')
        im = rasterize_svg(chrome_path, profile, path, size, dest)
    else:
        im = Image.open(path).convert('RGBA')
    if im.size != (size, size):
        im = im.resize((size, size), Image.LANCZOS)
    return im


def over(im, background):
    a = np.asarray(im.convert('RGBA')).astype(np.float64) / 255.0
    bg = np.array(background, dtype=np.float64) / 255.0
    return a[..., :3] * a[..., 3:4] + bg * (1.0 - a[..., 3:4])


def encode(tester, image, factor, layers, background, out):
    if not os.path.exists(tester):
        raise SetupError('build/CDFTester not found: cmake -S . -B build && cmake --build build')
    image.save(os.path.join(out, 'input.tga'))  # Pillow writes top to bottom, BGRA
    for i in range(layers):
        stale = os.path.join(out, 'out-%d.tga' % i)
        if os.path.exists(stale):
            os.remove(stale)
    proc = subprocess.run([tester, 'input.tga', '--factor', str(factor), '--layers', str(layers),
                           '--background', ','.join(map(str, background))],
                          cwd=out, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if proc.returncode != 0:
        raise SetupError('CDFTester failed (%d):\n%s' % (proc.returncode, proc.stdout.decode()))
    for i in range(layers):
        Image.open(os.path.join(out, 'out-%d.tga' % i)).convert('RGBA').save(
            os.path.join(out, 'layer-%d.png' % i))
    return os.path.join(out, 'layer-')


def serve(root):
    handler = functools.partial(QuietHandler, directory=root)
    server = ThreadingHTTPServer(('127.0.0.1', 0), handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server


class QuietHandler(SimpleHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def end_headers(self):
        self.send_header('Cache-Control', 'no-store')
        super().end_headers()


def capture(chrome_path, profile, port, prefix, size, holes):
    url = 'http://127.0.0.1:%d/%s?capture&size=%d&layers=%s%s' % (
        port, PAGE, size, '/' + prefix, '&holes' if holes else '')
    dom = chrome(chrome_path, profile, ['--window-size=1200,800', '--virtual-time-budget=20000',
                                        '--dump-dom', url])
    m = re.search(r'<pre id="capture"[^>]*>([^<]*)</pre>', dom)
    text = html.unescape(m.group(1)) if m else ''
    if not text.startswith('data:image/png;base64,'):
        raise SetupError('no WebGL capture (%s)' % (text or 'page did not answer'))
    return Image.open(io.BytesIO(base64.b64decode(text.split(',', 1)[1]))).convert('RGB')


def psnr(a, b):
    mse = np.mean((a - b) ** 2)
    return float('inf') if mse == 0 else 10.0 * np.log10(1.0 / mse)


def diff_image(a, b):
    # Largest channel error, x4, on a black -> red -> yellow -> white ramp.
    e = np.clip(np.max(np.abs(a - b), axis=2) * 4.0, 0.0, 3.0)
    rgb = np.stack([np.clip(e, 0, 1), np.clip(e - 1, 0, 1), np.clip(e - 2, 0, 1)], axis=2)
    return Image.fromarray((rgb * 255).astype(np.uint8))


def compare(webgl, ref):
    """Metrics of webgl against ref, and which variant of webgl fits ref best."""
    variants = {
        'upright': webgl,
        'mirror x': webgl[:, ::-1],
        'mirror y': webgl[::-1],
        'rotated 180': webgl[::-1, ::-1],
        'red/blue swapped': webgl[..., ::-1],
    }
    scores = {k: psnr(v, ref) for k, v in variants.items()}
    best = max(scores, key=scores.get)
    err = np.max(np.abs(webgl - ref), axis=2)
    return {
        'psnr': scores['upright'],
        'best': best,
        'variants': scores,
        'bad_pixels': float(np.mean(err > 32 / 255.0)) * 100.0,
        'max_error': int(round(err.max() * 255)),
    }


def write_report(out, title, panels, lines):
    cells = ''.join(
        '<figure><figcaption>%s</figcaption><div class="view"><img src="%s"></div></figure>'
        % (html.escape(caption), html.escape(src)) for caption, src in panels)
    page = """<!DOCTYPE html>
<html><head><meta charset="utf-8"><title>%(title)s</title>
<style>
body { font: 14px sans-serif; margin: 12px; background: #222; color: #eee; }
pre { background: #111; padding: 8px; }
.grid { display: flex; flex-wrap: wrap; gap: 8px; }
figure { margin: 0; }
.view { width: 384px; height: 384px; overflow: hidden; border: 1px solid #555; background:
  repeating-conic-gradient(#444 0 25%%, #333 0 50%%) 0 0 / 16px 16px; }
.view img { image-rendering: pixelated; transform-origin: 0 0; display: block; width: 384px; }
</style></head><body>
<h3>%(title)s</h3>
<pre>%(text)s</pre>
<p>Zoom <input id="zoom" type="range" min="1" max="16" step="0.5" value="1"> <span id="z">x1</span>
 &mdash; drag an image to move all of them.</p>
<div class="grid">%(cells)s</div>
<script>
var zoom = 1, x = 0, y = 0, drag = null;
function apply() {
  document.querySelectorAll('.view img').forEach(function(im) {
    im.style.transform = 'translate(' + x + 'px,' + y + 'px) scale(' + zoom + ')'; });
  document.getElementById('z').textContent = 'x' + zoom;
}
function clampXY() { var m = 384 * (zoom - 1); x = Math.min(0, Math.max(-m, x)); y = Math.min(0, Math.max(-m, y)); }
document.getElementById('zoom').oninput = function(e) {
  var c = 192, old = zoom; zoom = parseFloat(e.target.value);
  x = c - (c - x) * zoom / old; y = c - (c - y) * zoom / old; clampXY(); apply(); };
document.querySelectorAll('.view').forEach(function(v) {
  v.onmousedown = function(e) { drag = [e.clientX - x, e.clientY - y]; e.preventDefault(); }; });
window.onmouseup = function() { drag = null; };
window.onmousemove = function(e) { if (drag) { x = e.clientX - drag[0]; y = e.clientY - drag[1]; clampXY(); apply(); } };
</script></body></html>
""" % {'title': html.escape(title), 'text': html.escape('\n'.join(lines)), 'cells': cells}
    with open(os.path.join(out, 'report.html'), 'w') as f:
        f.write(page)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('images', nargs='+', help='reference (SVG or PNG), then other renderings to compare')
    p.add_argument('--factor', type=int, default=2, help='shrink factor of the encoder (default 2)')
    p.add_argument('--size', type=int, default=512, help='size of the reference and of the WebGL frame (default 512)')
    p.add_argument('--textures', help='prefix of existing layers PREFIX0..2.png, inside the repository: skip the encoding')
    p.add_argument('--out', help='output folder (default build/render_check/<name>)')
    p.add_argument('--background', default='255,255,255',
                   help='R,G,B colour the transparent pixels are a coverage of, for the encoder and the '
                        'comparisons (default 255,255,255; give the colour the --textures were encoded with)')
    p.add_argument('--min-db', type=float, help='fail when WebGL vs reference is below this PSNR')
    p.add_argument('--chrome', help='Chrome or Chromium executable')
    p.add_argument('--tester', default=os.path.join(ROOT, 'build', 'CDFTester'),
                   help='CDFTester executable (default build/CDFTester)')
    args = p.parse_args()

    layers = 3  # the demo shader samples three layers
    try:
        background = [int(v) for v in args.background.split(',')]
        assert len(background) == 3 and all(0 <= v <= 255 for v in background)
    except (ValueError, AssertionError):
        print('--background must be R,G,B with values 0 to 255', file=sys.stderr)
        return 2
    name = os.path.splitext(os.path.basename(args.images[0]))[0]
    out = os.path.abspath(args.out or os.path.join(ROOT, 'build', 'render_check', name))
    if os.path.relpath(out, ROOT).startswith('..'):
        print('--out must be inside the repository (it is served to Chrome)', file=sys.stderr)
        return 2
    os.makedirs(out, exist_ok=True)

    try:
        chrome_path = find_chrome(args.chrome)
        with tempfile.TemporaryDirectory(prefix='render_check_') as work:
            profile = os.path.join(work, 'profile')
            images = [load_image(chrome_path, profile, path, args.size, work) for path in args.images]
            images[0].save(os.path.join(out, 'reference.png'))

            if args.textures:
                prefix = os.path.abspath(args.textures)
                if os.path.relpath(prefix, ROOT).startswith('..'):
                    raise SetupError('--textures must be inside the repository')
                for i in range(layers):
                    if not os.path.exists(prefix + '%d.png' % i):
                        raise SetupError('missing texture ' + prefix + '%d.png' % i)
            else:
                if args.size % args.factor:
                    raise SetupError('--size must be a multiple of --factor')
                prefix = encode(os.path.abspath(args.tester), images[0], args.factor, layers, background, out)
            rel = os.path.relpath(prefix, ROOT).replace(os.sep, '/')

            server = serve(ROOT)
            try:
                port = server.server_address[1]
                webgl_im = capture(chrome_path, profile, port, rel, args.size, False)
                holes_im = capture(chrome_path, profile, port, rel, args.size, True)
            finally:
                server.shutdown()
    except (SetupError, subprocess.TimeoutExpired) as e:
        print('error: %s' % e, file=sys.stderr)
        return 2

    webgl_im.save(os.path.join(out, 'webgl.png'))
    holes_im.save(os.path.join(out, 'holes.png'))
    webgl = np.asarray(webgl_im).astype(np.float64) / 255.0
    holes = np.asarray(holes_im)
    hole_pixels = int(np.sum((holes[..., 0] == 255) & (holes[..., 1] == 0) & (holes[..., 2] == 255)
                             & np.any(holes != np.asarray(webgl_im), axis=2)))

    lines = ['source       %s' % args.images[0],
             'textures     %s0..%d.png%s' % (rel, layers - 1,
                                             '' if args.textures else ' (factor %d)' % args.factor),
             'frame        %dx%d, SwiftShader, background %s' % (args.size, args.size, args.background),
             'holes        %d pixels without layer' % hole_pixels, '']
    panels = [('reference: ' + os.path.basename(args.images[0]), 'reference.png'),
              ('WebGL', 'webgl.png'), ('WebGL, holes in magenta', 'holes.png')]
    failed = []
    for i, (path, im) in enumerate(zip(args.images, images)):
        ref = over(im, background)
        r = compare(webgl, ref)
        tag = 'vs %s' % os.path.basename(path)
        diff_name = 'diff_%d_%s.png' % (i, os.path.splitext(os.path.basename(path))[0])
        diff_image(webgl, ref).save(os.path.join(out, diff_name))
        if i > 0:
            im.save(os.path.join(out, 'compare_%d.png' % i))
            panels.insert(1 + i, (os.path.basename(path), 'compare_%d.png' % i))
            ref0 = over(images[0], background)
            lines.append('%-30s %6.2f dB' % ('%s vs %s' % (os.path.basename(path), os.path.basename(args.images[0])),
                                            psnr(ref, ref0)))
        panels.append(('|WebGL - %s| x4' % os.path.basename(path), diff_name))
        lines.append('WebGL %-24s %6.2f dB, %5.2f %% pixels off by > 32, max %d' % (
            tag, r['psnr'], r['bad_pixels'], r['max_error']))
        lines.append('      variants: ' + ', '.join('%s %.1f' % kv for kv in r['variants'].items()))
        if r['best'] != 'upright':
            failed.append('WebGL %s fits better %s (%.1f dB vs %.1f upright)' % (
                tag, r['best'], r['variants'][r['best']], r['psnr']))
        if i == 0 and args.min_db is not None and r['psnr'] < args.min_db:
            failed.append('WebGL %s: %.2f dB < --min-db %.2f' % (tag, r['psnr'], args.min_db))
    lines.append('')
    lines += ['FAIL: ' + f for f in failed] or ['OK']

    with open(os.path.join(out, 'report.txt'), 'w') as f:
        f.write('\n'.join(lines) + '\n')
    write_report(out, 'Render check: ' + name, panels, lines)
    print('\n'.join(lines))
    print('report: ' + os.path.join(out, 'report.html'))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
