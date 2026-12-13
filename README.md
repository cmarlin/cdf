Testing the concept of "Cascaded Distance Field"
The concept is an extension of distance field for texture alpha-cut but combined with many textures (maybe 4)
The goal is to create a kind of vector rendering.
Advantage
  * sharp edges
  * GPU compatible
  * Alpha-edge compatible (we can compute alpha coverage of pixel)
  * texture compression compatible
  * short shading
  * degrade compatible (based on texture internal color value)

Disavantage
  * Details limited to texture used as support. In fact it need twice the resolution of the details
    so, drawing musn't have tiny details. we needs custom or compatible SVG files
  * need many (up to 4 in theory) textures to draw any color pattern


Demo
http://cmarlin.github.io/cdf/index.html
Local demo (WebGL refuses file:// textures, serve the folder over HTTP):
  python3 -m http.server 8000 --bind 127.0.0.1 -d docs
  then open http://127.0.0.1:8000/ (Chrome, Chromium or Firefox)
Render bench (encodes, renders the demo shader in headless Chrome, compares):
  tools/render_check.py docs/sprout.svg                 # original test image
  tools/render_check.py REF.png OTHER.svg --factor 2    # other renderings to compare
  tools/render_check.py REF.png --textures docs/NAME-   # existing layers, no encoding
  then open build/render_check/<name>/report.html (side by side, synchronized zoom)
  (white background by default; --background R,G,B, e.g. 0,0,0 for layers encoded on black)
Demo layers on white: tools/render_check.py docs/patrick_star_512.png docs/patrick_star.svg
  then copy build/render_check/patrick_star_512/layer-N.png to docs/patrick_star-N.png

Build
  cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
  cmake --build build
  ./build/CDFTester image.tga      # 32-bit TGA in, out-0.tga..out-2.tga (3 layers, /4; --factor f --layers N --background R,G,B)
  (Visual Studio: open CDF.sln)
  ctest --test-dir build          # measurement bench, non regression on the corpus

Documentation
See [ARCHITECTURE.md](ARCHITECTURE.md) for the encoding pipeline, the texture
format, the GPU decoder, the state of each source file (live vs dead code) and
known issues.
See [ROADMAP.md](ROADMAP.md) for the planned work: a best-effort mode and a
guaranteed mode with a contract on the image, and correction of images that break it.


