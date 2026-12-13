# Architecture de CDF (Cascaded Distance Field)

Ce document décrit la méthode, le pipeline d'encodage **tel qu'implémenté dans le
code** (et non tel que le décrivent les notes de recherche), le format des textures
produites, le décodage côté GPU, puis l'état réel de chaque fichier source : ce qui
est vivant, ce qui est mort, et les bogues/limites repérés à la lecture.

Vocabulaire :

| Terme | Sens |
|---|---|
| **HR** | image d'entrée, haute résolution (`InputData`) |
| **LR** | textures de sortie, basse résolution (`OutputData`), `HR / facteur entier f` |
| **Cluster** | zone connexe (4-connexité) de pixels HR de même pseudo-luminance |
| **Couche / layer** | une texture LR ; regroupe un ensemble de clusters |
| **Conflit** | deux clusters liés (voisins à l'échelle LR) affectés à la même couche |
| **Distance** | distance de Chamfer (3 axial, 4 diagonal) au plus proche pixel d'une couche |

---

## 1. Principe

Un *signed distance field* (SDF) classique stocke dans chaque texel la distance signée
à la frontière d'une forme. Échantillonnée avec interpolation linéaire puis seuillée
dans le shader, la frontière est replacée avec une précision sous-texel, d'où des
contours nets quelle que soit la taille à l'écran.

L'idée du CDF : à quelques texels à l'extérieur d'un cluster, la distance est saturée
et l'information devient inutile. On peut donc y stocker la distance d'un **autre**
cluster. En empilant N couches et en décidant au shader « la première couche dont
l'alpha dépasse le seuil gagne », une image à zones de couleur unie tient dans
beaucoup moins de N textures pleines. Exemple canonique : un drapeau italien tient
dans deux couches (la distance du vert sert aussi pour le rouge).

Conséquence : la qualité dépend de la **répartition des clusters entre couches**.
Deux clusters voisins dans la même couche se masquent mutuellement dans la bande où
leurs champs de distance se chevauchent : c'est un conflit, mesuré (étape 3) et
minimisé (étape 4).

---

## 2. Pipeline d'encodage

Point d'entrée : `EncodeCDF()` dans `CDFLibrary/src/CDFLibrary.cpp`.

```
InputData (RGBA8, W×H)                        OutputData (N × RGBA8, w×h), w = W/f, h = H/f
 │
 ├─1. pseudo-luminance C8      computePseudoLuminosity()   CDFLibrary.cpp
 │     (R + 2G + B) >> 2, puis & 0xFC  →  64 niveaux
 │
 ├─2. clusters                 tagCluster()                FillArea.cpp
 │     composantes 4-connexes de même C8 ; id = ordre de découverte
 │     → std::vector<ClusterId> (unsigned), taille W×H
 │
 ├─3. graphe de conflits       extractCluster()            ExtractCluster.cpp + VTCluster.hpp
 │     sommet = cluster, arc pondéré = co-présence dans deux tuiles LR voisines
 │     → ClusterGraph (vecteurs indexés par id de cluster)
 │
 ├─4. affectation aux couches  extractLayers()             ExtractLayer.cpp
 │     glouton : plus gros cluster d'abord, couche avec le moins de conflits
 │     → std::vector<LayerId> layerOf (couche de chaque cluster)
 │
 └─5. écriture des couches     splitBuffer()               SplitColorToLayer.cpp
       pour chaque couche : masque HR → distances → 4 échantillons par texel LR
       → RGB = couleur du pixel de couche le plus proche, A = distance signée (8 bits)
```

Toutes les structures intermédiaires sont des `std::vector` locaux à `EncodeCDF`.
Seuls les buffers de sortie appartiennent à l'appelant. La bibliothèque ne fait
aucune allocation explicite et ne libère rien.

### Étape 1 — pseudo-luminance (`computePseudoLuminosity`)

`lum = (R + 2G + B) >> 2` (0..255), puis `cluster = lum & 0xFC` : les deux bits de
poids faible sont jetés, il reste **64 niveaux**. Le canal alpha de l'entrée est
**ignoré**. D'autres quantisations (16 et 4 niveaux) sont laissées en commentaire.

Conséquence sur la qualité : une image antialiasée porte sur chaque contour une
rangée de pixels intermédiaires, chacun dans un niveau différent, donc autant de
clusters d'un seul pixel. Sur `patrick_star_512.png` : **13 556 clusters** pour
262 144 pixels. Ces micro-clusters sont la principale source de conflits.

### Étape 2 — étiquetage (`tagCluster`, `FillArea.cpp`)

Balayage raster ; tout pixel non étiqueté (`~0`) démarre un nouveau cluster, propagé
par un remplissage par segments (`tagArea`), adaptation du *seed fill* de Paul
Heckbert (Graphics Gems 1990). La propagation ne suit que les 4 voisins axiaux :
deux zones ne se touchant que par un coin restent distinctes. Coût en O(W×H) : chaque
pixel est étiqueté une fois, et relu au plus quelques fois par les segments voisins.

`tagArea` travaille avec une **pile explicite** de segments (`std::vector<Segment>`),
comme l'original de Heckbert. La version d'origine était récursive : la profondeur
d'appel croissait avec la longueur de la zone, et une image 512×512 faite de colonnes
de 1 pixel reliées en serpentin faisait déborder la pile (segfault). Les segments
sont en `int` (ils étaient en `short`, limités à 32 767). Les identifiants produits
sont inchangés : ils dépendent de l'ordre du balayage raster, pas de l'ordre de
remplissage.

### Étape 3 — graphe de conflits (`extractCluster`, `VTCluster.hpp`)

Pour chaque paire de tuiles LR adjacentes horizontalement ou verticalement, on
compare les quatre **coins** de ces deux tuiles, c'est-à-dire des blocs HR de f×f
pixels (4×4 pour f=4) pris en UL, UR, DL et DR. Quatre comparaisons par tuile :
UL↔UR, UL↔DL, UL↔DR, DL↔UR. Pour chaque couple `(a, b)` avec `a` présent dans le
premier bloc, `b` dans le second et `a ≠ b`, `ClusterGraph::addLink` ajoute 1 au poids de l'arc `a→b` et
symétriquement `b→a`.

Un arc existe donc dès que deux clusters partagent un voisinage de texel : c'est
précisément la condition pour que leurs champs de distance se chevauchent s'ils
sont dans la même couche. Un cluster isolé dans ses tuiles n'a aucun arc.

Le graphe (`VTCluster.hpp`) est un `std::vector<std::vector<VTLink>>` : une entrée
par id de cluster, avec la liste de ses arcs triée par voisin. Les ids étant
consécutifs (0 à C−1, C = id max + 1), un cluster isolé a une entrée vide. Les ids
distincts d'un bloc de f×f pixels sont collectés en O(1) par pixel à l'aide d'une
marque par bloc (`_stamp`), au lieu d'un `find` linéaire. Complexité :
O(tuiles × f² + arcs).

### Étape 4 — affectation aux couches (`extractLayers`, `ExtractLayer.cpp`)

Heuristique gloutonne en deux temps :

1. tri (`std::stable_sort`) des clusters par somme des poids de leurs arcs
   décroissante (`ClusterGraph::sumOfWeights`), à poids égal ordre croissant des ids ;
2. pour chaque cluster dans cet ordre, choix de la couche qui minimise la somme des
   poids des arcs le reliant à des clusters **déjà placés** dans cette couche
   (`countConflictsPerLayer`). En cas d'égalité, la couche d'indice le plus faible.

La valeur retournée est la somme de ces minima, soit le poids des conflits non
résolus ; `sumOfConflicts()` fournit le dénominateur affiché par le tester.
Complexité O(C × N × degré moyen). Aucune optimisation globale (ni recuit ni
échange) : le résultat dépend de l'ordre de visite, donc de l'ordre des égalités
du tri (stable depuis la phase 0.3 ; auparavant `std::sort`, dont l'ordre des
égalités dépendait de l'implémentation de la STL).

Le résultat est `layerOf[cluster]` (`LayerId`, 8 bits).

### Étape 5 — écriture d'une couche (`splitBuffer`, `SplitColorToLayer.cpp`)

Pour une couche (les clusters dont `layerOf` vaut cet indice) :

1. **Masque HR** : `nearestDistance = 0` et `nearestPixel = soi-même` pour les pixels
   de la couche ; `SHRT_MAX` et `~0` ailleurs.
2. **Distance extérieure** `d_out` : deux passes de Chamfer 3/4 (`diffuseDistances`),
   en `int`, avec propagation du pixel source le plus proche (`nearestPixel`).
3. **Distance intérieure** `d_in` : astuce « signée ». On pose
   `nearestInsideDistance = -d_out` pour les pixels extérieurs et `SHRT_MAX` pour les
   pixels intérieurs, puis on relance `diffuseDistances`. Les valeurs négatives se
   propagent vers l'intérieur et mesurent la profondeur de chaque pixel de la couche.
4. **Échantillonnage** : pour chaque texel LR (i, j), quatre pixels HR pris au centre
   de la tuile, aux offsets `f/2` et `(f-1)/2` en x et y : (1,1), (1,2), (2,1),
   (2,2) pour f=4.

Pour chaque texel, avec `S = d_out(UL)+d_out(UR)+d_out(DL)+d_out(DR)` :

```
si S <= 6        (moyenne <= 1,5 unité de Chamfer)  → texel considéré intérieur
    alpha = 128 + 2 + S_in/4       (S_in = même somme sur d_in)
sinon            → texel extérieur
    alpha = 128 + 2 - S/4
alpha borné à [0, 255]
```

**alpha = 128 est la frontière** ; alpha > 128 = intérieur d'un cluster de la couche,
alpha < 128 = extérieur. La pente est d'une unité d'alpha par unité de Chamfer de
la distance moyenne des quatre échantillons, soit 3 unités par pixel HR et 12 par
texel LR pour f=4.
Le `+2` décale légèrement la frontière (un texel posé sur le bord sort à 130).

**RGB** = moyenne des couleurs des quatre pixels `nearestPixel` des quatre
échantillons, c'est-à-dire de pixels qui **appartiennent** à la couche. La couleur
n'est donc jamais mélangée avec l'arrière-plan : seul l'alpha encode la couverture.
Elle peut en revanche mélanger deux clusters différents d'une même couche, si les
quatre échantillons n'ont pas le même plus proche cluster.
Un texel éloigné de tout pixel de la couche garde la couleur du pixel de couche le
plus proche (champ saturé) avec un alpha nul.

Cas particulier : si la couche est vide (`pixelCount == 0`), la fonction retourne
sans toucher au buffer, que l'appelant doit donc avoir initialisé.

### Contrat de l'API publique (`CDFLibrary.h`)

- `EncodeCDF(result, config, outputData, inputData, callback, userData)`.
- Contrôles effectués : `out ≤ in`, `out` divise `in` (facteur entier, indépendant
  en x et y), `config.m_layer ≤ CDF_MAX_LAYERS` (8), les `m_layer` premiers buffers
  non nuls.
- Contrôles **absents** : `m_layer == 0`, dimensions nulles, buffer d'entrée nul
  (`_inputData.m_bufferRGBA8`) et taille des buffers (voir §6).
- `EncodeConfiguration` ne contient que `m_layer` ; le facteur de réduction est
  implicite dans les dimensions de `OutputData`.
- `EncodeResult::m_msg` est une chaîne littérale (typée `char*` non const) ou `NULL`.
- Le callback reçoit `EncodeEvent_C8` et `EncodeEvent_ClusterId` comme simples
  notifications d'avancement ; **aucune donnée n'y est attachée** (voir §5).

---

## 3. Décodage côté GPU (démo `docs/WebGL_Quad.html`)

Les N textures sont échantillonnées en filtrage linéaire : c'est l'interpolation de
l'alpha qui replace la frontière entre les texels. Le shader composite de l'arrière
vers l'avant :

```glsl
vec4 c = vec4(color[N-1].rgb, 1.0);
for k = N-2 .. 0:
    w = clamp((color[k].a - 125/255) / (3/255), 0, 1);
    c = mix(c, vec4(color[k].rgb, 1.0), w);
```

Une couche dont l'alpha est sous le seuil est transparente et laisse voir la couche
en dessous : c'est l'effet « cascade ». La dernière couche est toujours affichée en
opaque, quel que soit son alpha : un pixel qu'aucune couche ne couvre (un « trou »
d'encodage) prend donc la couleur RGB de la dernière couche, sans signal visuel. Le
magenta n'apparaît que dans la variante « no AA » du shader, laissée en commentaire.

La bande d'antialiasing est très étroite (125 → 128 sur 255) : en pratique un seuil
dur avec un léger lissage. Un shader « propre » (via `fwidth`) est évoqué en
commentaire, non implémenté.

La démo retourne les deux coordonnées de texture (`1-s, 1-t`) : c'est ce qui
compense l'orientation des `patrick_star-N.png` du dépôt, produits par l'ancienne
chaîne (descripteur TGA faux, §6.11). Des textures régénérées par `CDFTester` sont
déjà dans le bon sens : si on les remplace, il faut retirer ce retournement.

Le canvas est le plus grand carré qui tient dans sa colonne (et dans la fenêtre),
centré, et sa taille en pixels correspond à sa taille affichée multipliée par le
rapport de pixels de l'appareil : la texture carrée n'est jamais étirée.

---

## 4. Chaîne de build

Deux chaînes de build coexistent, avec la même liste de sources pour la bibliothèque
(`CDFLibrary.cpp`, `ExtractCluster.cpp`, `ExtractLayer.cpp`, `FillArea.cpp`,
`SplitColorToLayer.cpp`, `Verify.cpp`, `CellSolver.cpp`, `Correction.cpp`) et pour le tester (`CDFTester.cpp`,
`DumpBuffer.cpp`). CMake construit en plus `cdf_verify` (outils du mode garanti,
§7).

**CMake (Linux, macOS, Windows)** :

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/CDFTester image.tga      # écrit out-0.tga, out-1.tga, out-2.tga
```

L'option `CDF_BUILD_TESTER` (activée par défaut) contrôle la construction du tester.
C++11 requis. Pas d'en-tête précompilé : `stdafx.h` est inclus en tête de chaque
source, comme le font déjà les fichiers.

**Visual Studio** : `CDF.sln` (Visual Studio Express 2012, toolset v110, Win32,
Debug et Release) avec en-tête précompilé (`stdafx.cpp`).

Portabilité : `stdafx.h` n'inclut plus `<tchar.h>` (Windows) mais `<limits.h>` et,
pour le tester, `<stdlib.h>` ; la bibliothèque inclut aussi `<string.h>`. Ces en-têtes
étaient tirés implicitement par MSVC. `_MAX_PATH` (Windows) est remplacé par une
taille constante. Le type `signed` a été remplacé par `int` : c'est le même type
en C++ standard, le changement est purement cosmétique.

`CDFTester` lit un TGA true colour de 24 ou 32 bits, compressé ou non, quelle que
soit son origine (le buffer est toujours lu avec la ligne 0 en haut), et écrit des
TGA 32 bits à origine en haut à gauche. Codes de retour : 0 succès, 1 usage,
2 entrée illisible ou non prise en charge, 3 échec de l'encodage.

**Banc de mesure et tests** (`tests/`) : `cdf_bench` encode des images, décode les
couches avec une réplique logicielle du shader de la démo (`Decoder.cpp`), calcule
les métriques (`Metrics.cpp`) et compare le résultat avec `tests/baseline.txt`
(empreinte des couches et métriques). Le corpus est synthétique (`Image.cpp`) et
complété par `tests/data/patrick_star_512.tga`.

```sh
ctest --output-on-failure                               # non régression sur le corpus
./build/cdf_bench --corpus --table                      # mesures courantes
./build/cdf_bench --corpus --baseline tests/baseline.txt --allow-change   # après un changement voulu
./build/cdf_bench --corpus --update tests/baseline.txt  # après validation
./build/cdf_bench --corpus --outdir /tmp/cdf            # images décodées et cartes d'erreur
```

Le test échoue dès que l'empreinte des couches change ; `--allow-change` l'accepte si
aucune métrique ne se dégrade de plus de 0,1 (point ou dB). La mise à jour de la
ligne de base est un changement de comportement : elle se relit dans le diff.

`CDFEncoder.csproj` : GUI WinForms en C# qui pilote ImageMagick (`convert`) pour
préparer l'entrée puis lance l'encodage. Windows uniquement, hors CMake.

Vérification : construit avec g++ 13 et clang 18 (Linux), en Debug et Release. Le
tester encode `patrick_star_512.png` (converti en TGA) en ~0,07 s. Au moment du
portage, la sortie était octet pour octet identique à celle du code d'origine
compilé manuellement avec les mêmes contournements (3 couches, facteur 4) ; ce
n'est plus le cas depuis les corrections de la phase 0.2 et le changement d'ordre
des égalités de la phase 0.3, qui ont tous deux un test de non-régression
(`cdf_bench`, `tests/baseline.txt`). Le pourcentage de conflits affiché par le
tester (« 9,89 % » au moment du portage) suppose une entrée écrite de bas en haut,
comme la produit ImageMagick ; le lecteur tient désormais compte du descripteur.

Deux pièges de dépôt :

- **`docs/` est dans `.gitignore`** (`[Dd]ocs`, ainsi que `*.png` et `*.svg`) alors
  que ses fichiers sont suivis (ajoutés avec `-f`). Tout nouveau fichier dans
  `docs/` est silencieusement ignoré par `git add`.
- La branche `gh-pages` porte un commit (b7b9505, 21/04/2015) postérieur au dernier
  commit de `master` : « renaming, simplify distance computing, handle translucency ».
  Il ne touche que des fichiers hors build. **Aucun travail sur la transparence
  n'a atteint le code vivant.**

---

## 5. Code mort et incohérences

### Fichiers supprimés (code mort d'origine)

Ces fichiers n'étaient dans aucun projet de build et n'étaient appelés nulle part ;
ils ont été retirés du dépôt, l'historique git les conserve.

| Fichier | Contenu | Raison de la suppression |
|---|---|---|
| `CDFLibrary/src/SeedFill.cpp` | *Seed fill* de Paul Heckbert (Graphics Gems, 1990), recopié tel quel. | Ne compilait pas (`pixelread()` déclaré sans arguments, `pixelwrite` absent). `FillArea.cpp` en est l'adaptation fonctionnelle. |
| `CDFLibrary/src/SplitColorToLayer_SEDT.cpp` | Variante de l'étape 5 avec une transformée euclidienne des distances (`GenerateSEDT`, `splitBuffer2`). | Incluait `SEDT.h`, absent du dépôt depuis le commit d079b17 : ne compilait pas. Variante de toute façon inférieure au code vivant (un échantillon par tuile au lieu de quatre, aucune couleur, rayon en dur). Le message du commit « Update Chamfer to SEDT » est trompeur : **le code vivant utilise Chamfer, pas SEDT**. |
| `CDFLibrary/src/FillHoles.cpp` / `.hpp` | Remplissait les texels d'alpha nul en propageant la couleur du texel non vide le plus proche. | Jamais appelé, et sans objet : un texel extérieur reçoit déjà la couleur de son `nearestPixel`. |
| `CDFTester/targa.c` / `targa.h` | Lecteur TGA tiers (Joshua S. English). | Doublon de `tga.h`, seul utilisé par `DumpBuffer`. |

### Code commenté dans les fichiers vivants (à purger)

- `CDFLibrary.cpp` : réduction de la carte des clusters en LR (`shrink2DBufferUI`) et
  image de référence LR (`shrink2DBuffer4UB`) ; fonctions depuis disparues du dépôt.
- `SplitColorToLayer.cpp` : cas « image entièrement couverte » et calcul de
  `dStep/oStep` ; `std::vector<unsigned> trash` alloué pour la seconde propagation.
- `CDFTester.cpp` : FreeImage, corps vides des handlers de callback.

### API inutilisée

- `EncodeEvent` porte `m_data`, `m_width`, `m_height` : **jamais renseignés**. Les
  deux événements émis ne transportent rien ; `EncodeEvent_Result` n'est jamais émis.
- `CDF_LIBRARY_VERSION_MAJOR/MINOR` à 0 et jamais exploités.

### Divers

- `CDFTester/circle.bat` génère une image de test avec ImageMagick ; sans rapport avec
  le build.
- `CDFTester/ReadMe.txt` est le texte standard généré par l'assistant Visual Studio.
- `tga.h` est le seul lecteur/écrivain TGA (le doublon `targa.c`/`targa.h` a été
  supprimé, voir plus haut).
- `issues.txt` et `CDFLibrary/ReadMe.txt` (notes de recherche) sont encodés en
  ISO-8859-1, pas en UTF-8.

---

## 6. Bogues et limites repérés à la lecture

Cette liste décrit le code d'origine. Les points **1, 2, 3, 7, 8, 9, 11 et 12 sont
corrigés** (ROADMAP 0.2), le point **10** également (ROADMAP 0.3) : chaque correction a son test dans `tests/unit_tests.cpp`
(`ctest`, `cdf_unit_tests`, `cdf_tester_*`). Les points 4, 5, 6 et 10 restent ouverts
et sont traités par la ROADMAP (B3, B2, B2).

1. **Facteur non carré** : dans `extractCluster`, les deux facteurs sont inversés.
   L'offset vertical vaut `j*_inWidth*widthRatio` au lieu de `heightRatio`, et
   l'offset horizontal `i*heightRatio` au lieu de `widthRatio`. Correct uniquement si
   les deux facteurs sont égaux.
2. **`m_layer == 0`** : `layerWithLeastConflicts` reste à `-1` et `extractLayers`
   écrit dans `_layers[-1]`, hors limites. Non validé par `EncodeCDF`.
3. **Métrique d'erreur faussée** : `sumOfConflicts` additionne les arcs dans les deux
   sens, alors que `extractLayers` compte chaque paire en conflit une seule fois. Le
   pourcentage affiché est donc **la moitié** du taux réel (9,89 % affiché ≈ 19,8 %).
4. **Position de la frontière** : le pixel intérieur qui borde un pixel extérieur
   obtient `d_in = 0` là où ce pixel extérieur obtient `d_out = 3`. La frontière
   (alpha 128) se place donc environ un demi-pixel HR à l'intérieur du trait, et le
   `+2` ajoute un léger biais dans le même sens. Un `TODO` de l'auteur signale déjà
   ce point (« avg could be an error »).
5. **Alpha d'entrée ignoré** : l'antialiasing de l'image source n'est pas exploité
   (il engendre des micro-clusters) et la transparence n'est pas gérée.
6. **Micro-clusters** : aucun filtre ne fusionne les clusters plus petits qu'une
   tuile ; ils génèrent des conflits artificiels et encombrent le graphe.
7. **Bords de l'image** : `extractCluster` parcourt les tuiles (i, j) avec
   i < w-1 et j < h-1. La dernière rangée et la dernière colonne de tuiles sont bien
   lues, en tant que DL, UR ou DR, mais deux adjacences n'y sont jamais comparées :
   DL↔DR sur la dernière rangée (voisins horizontaux) et UR↔DR sur la dernière
   colonne (voisins verticaux). Les arcs correspondants manquent donc dans le graphe.
   Cas limite : si la sortie fait 1 texel de large ou de haut, aucune tuile n'est
   comparée. Le graphe est vide, aucun cluster n'est affecté à une couche, les
   buffers de sortie ne sont pas écrits, et le pourcentage affiché est 0/0 (NaN).
8. **Robustesse API** : dimensions nulles (division par zéro), taille des buffers non
   vérifiée, littéraux affectés à `char*` (avertissement ISO C++), `printf` dans la
   bibliothèque (pas de journal configurable), `assert` placé après le
   déréférencement dans `countConflictsPerLayer`, buffer d'entrée nul non détecté.
9. **Tester** : `inDataHR` et les buffers de sortie fuient si l'encodage échoue
   (`return -1` sans libération). Si le fichier d'entrée ne s'ouvre pas, le tester
   s'arrête sans message avec le code 0 (succès).
10. **Performances** : `std::map`/`std::set` partout, `find` linéaire sur vecteurs
    dans `addClusterLink`. **Corrigé (0.3)** : `ClusterGraph`, `layerOf` et la
    marque par bloc remplacent ces structures. Mesure A/B (même machine, build
    Release, temps réel de `CDFTester`, fichier lu et couches écrites compris) :
    `cartoon2048` 1,02 → 0,58 s, `noise2048` 1,95 → 0,75 s, `patrick` 0,34 →
    0,07 s, soit un facteur 1,7 à 4,9, loin des 10 à 100 espérés : la lecture de
    l'image et les deux Chamfer de l'étape 5 dominent désormais. Le tri stable a
    modifié l'ordre des égalités, d'où un nouveau `tests/baseline.txt` (mêmes
    poids de conflits ; `checker8` et `noise` s'améliorent, `lines_diag` et
    `patrick` se dégradent de moins d'un point).
11. **Orientation des TGA** : le lecteur ignore le descripteur de l'entrée, et
    `DumpBuffer` écrit les lignes dans l'ordre du buffer, donc dans celui du fichier
    d'entrée. Il pose pourtant `DESCRIPTOR_H_FLIP = 0x32`, qui active le bit 5
    (de haut en bas) **et** le bit 4 (de droite à gauche), et déclare 2 bits d'alpha
    au lieu de 8. Avec une entrée ImageMagick (de bas en haut, de gauche à droite),
    les fichiers produits se lisent retournés sur les deux axes. La démo WebGL
    compense par `(1-s, 1-t)`.
12. **Lecture TGA compressée (RLE) fausse** (`tga.h`) : pour un paquet répété,
    `iRLE` garde le bit `0x80`, et la boucle copie environ 128 + n pixels au lieu de
    n + 1, ce qui **déborde du buffer**. Un paquet brut lit n pixels au lieu de n + 1.
    Par ailleurs, `width` et `height` sont des `short` signés, et ni `bits` (8, 16, 24
    ou 32) ni l'orientation ne sont vérifiés.

### Mesure sur le corpus de référence

Ces chiffres sont produits par le banc de mesure `cdf_bench` (voir §4), avec f = 4
et N = 3 : les couches sont décodées par une réplique logicielle du shader de la
démo, puis comparées à l'image source. « Hors bande » exclut les pixels dont la
couleur change à moins d'un pixel dans la source (pixels antialiasés et traits
fins). À recalculer avec `cdf_bench --corpus --table` après toute modification de
l'encodeur.

| Cas | Forte erreur | Hors bande | Sans couche | PSNR |
|---|---|---|---|---|
| `disk` | 1,08 % | 0,00 % | 0,00 % | 23,35 dB |
| `flag` | 0,78 % | 0,00 % | 0,00 % | 27,37 dB |
| `checker8` | 22,80 % | 2,63 % | 0,00 % | 10,18 dB |
| `lines_h` (traits de 1 à 4 px) | 2,63 % | 0,00 % | 0,80 % | 24,11 dB |
| `lines_diag` | 12,95 % | 0,12 % | 6,77 % | 15,88 dB |
| `cross_texel`, `cross_cell` | 0,79 % | 0,01 % | 0,00 % | 27,9 / 29,3 dB |
| `wheel5` | 3,24 % | 0,09 % | 0,00 % | 22,01 dB |
| `rings` | 8,94 % | 0,05 % | 0,00 % | 18,13 dB |
| `noise` | 60,21 % | 0,00 % | 10,21 % | 10,89 dB |
| `patrick` | 4,53 % | 0,29 % | 1,27 % | 24,07 dB |
| `patrick_flipped` | 4,54 % | 0,29 % | 1,30 % | 24,11 dB |

Sur `patrick`, par couleur exacte de la source :

| Couleur de référence | Surface | Forte erreur | Dont sans couche |
|---|---|---|---|
| noir (0, 0, 0) : fond et traits | 51,8 % | 1,3 % | 0,2 % |
| rose (252, 136, 111) : corps | 26,8 % | 0,0 % | 0,0 % |
| vert (178, 219, 31) : short | 5,1 % | 0,2 % | 0,1 % |
| blanc (255, 255, 255) | 1,7 % | 5,0 % | 0,3 % |
| violet (115, 82, 163) | 1,5 % | 0,1 % | 0,0 % |
| rouge foncé (125, 11, 1) | 0,9 % | 0,0 % | 0,0 % |
| autres couleurs (pixels de contour) | 12,2 % | 30,9 % | 9,9 % |

Faits mesurés :

- Les zones de couleur unie sont reproduites à moins de 0,2 % près ; l'essentiel
  des erreurs de `patrick` (31 %) se trouve sur les 12 % de pixels qui n'ont pas la
  couleur d'une zone, c'est-à-dire les pixels intermédiaires des contours. Le
  décodage à seuil dur ne peut pas les reproduire : leur couleur est un mélange.
- La mesure « hors bande » sous-estime l'erreur des traits fins : un trait de un à
  quatre pixels est entièrement dans la bande, puisque chacun de ses pixels touche
  une autre couleur. Sur `lines_h`, 57 % des pixels noirs du trait sont en erreur
  alors que la mesure hors bande vaut 0 %.
- L'orientation de lecture change le résultat (`patrick` et `patrick_flipped`) :
  l'affectation gloutonne dépend de l'ordre de découverte des clusters.
- Le damier de deux texels et le bruit sont hors de portée du mode actuel, comme
  prévu par la ROADMAP (contrat R1 et R2).

---

## 7. Mode garanti (phase 2 de la ROADMAP)

Le mode garanti est décrit dans [docs/guaranteed_mode.md](docs/guaranteed_mode.md)
(fichier ajouté avec `git add -f`, `docs/` étant ignoré) : grille des texels, des
cellules et des fenêtres, propriété d'un texel, conditions (a) à (d), garantie,
contrat R1/R2, changement de couche, solveur exact (G4) et vérificateur (G3).

Il réutilise le pipeline ci-dessus pour tout ce qui est en amont des zones
(pseudo-luminance et `tagCluster` aujourd'hui, zones B1/B2 demain) et ajoute ses
propres composants, décrits dans ce document au fur et à mesure de leur livraison.

**Vérificateur du contrat (G3)** : `CDFLibrary/src/Verify.cpp` (bibliothèque) et
`tools/cdf_verify.cpp` (outil). `cdf_verify image.tga --factor 4 --layers 3 --d 5.66
--K 2 [--map carte.tga] [--list-zones] [--strict]` vérifie les règles R1 (taille des
détails, ouverture morphologique discrète sur un réseau à quart de pixel) et R2
(densité des fenêtres de texel) sur les zones de l'image, écrit la carte des
violations et un rapport avec les réglages qui suffisent (`d_min`, `K_min`).
Linéaire, indépendant de tout encodage. La segmentation des zones est pour
l'instant celle de l'étape 1–2 ci-dessus (`segmentZones`, à remplacer par les
zones B1/B2) : les rapports du corpus (`docs/guaranteed_mode.md`, §9) restent
dominés par ses micro-zones. Un test `ctest` (`cdf_verify_patrick`) lance l'outil
sur `tests/data/patrick_star_512.tga`.

**Solveur exact (G4)** : `CDFLibrary/src/CellSolver.{hpp,cpp}` (bibliothèque,
sans outil en ligne de commande à ce stade). À partir d'une carte de zones et
d'une affectation initiale des zones aux couches (le glouton `extractLayers`
actuel via `greedyLayerOf`, en attendant B5), il construit le modèle de cellules
du document (§3 et §8), projette la table `owner(k, t)` (un texel n'appartient
qu'à une zone pour laquelle il est actif), relève les cellules en conflit,
résout exactement chaque composante en conflit par recherche avec retour
arrière (fermeture 3 × 3 de la condition (d), croissance et relâchement des
cellules voisines, revérification des règles après chaque choix). Une
composante insoluble est réduite en un noyau irréductible (cellules dont les
contraintes seules sont contradictoires) et son aire de conflit (cellules
touchées par la recherche à son impasse la plus profonde) est rapportée pour
la correction des zones (G6). La recherche est bornée (pas, cellules ajoutées)
et les composantes qui dépassent la borne sont déclarées telles. Les tests
unitaires vérifient des cas construits à la main (bandes, croix, jonction en
Y, roues paires et impaires, règle (b)). L'écriture des textures à partir de
la table n'est pas faite : elle dépend de B3.

**Correction des zones (G6)** : `CDFLibrary/src/Correction.{hpp,cpp}` (bibliothèque),
exposée par l'option `--correct FILE.tga` de `cdf_verify`. Principe : le contrat ne
refuse jamais une image, il la corrige explicitement et le rapporte. Chaque tour
rogne les zones dont une partie est plus fine que `d` (R1 : leurs pixels trop fins
sont donnés aux zones voisines, c'est l'ouverture morphologique de la règle, qui
arrondit les angles vifs), épaissit ou supprime les zones entièrement trop fines
(traits, points, selon la politique `--thin-policy`), fusionne dans chaque fenêtre
en violation la zone de moindre importance (aire × contraste) (R2), puis relance le
solveur sur les noyaux insolubles et fusionne dans leur aire de conflit ; la boucle
s'arrête à la stabilisation ou à `maxRounds`. Le rapport liste les événements
(rognage, épaississement, fusion, règle, zones, pixels). Mesurée pour l'instant
seulement sur la segmentation de remplacement (qui n'a pas de zones à protéger :
`patrick_star_512.tga` est réduit à 4 zones) ; les tests unitaires
(`testCorrectionThinLine`, `testCorrectionSolverAndDensity`) portent sur des cas
construits. Non fait : masque de priorité, déplacement de jonction, encodage de
l'image corrigée (G7, dépend de B3). Détails dans `docs/guaranteed_mode.md`, §12.
