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
| **Cluster** | zone connexe (4-connexité) de pixels HR de même couleur (à la tolérance `m_colourTolerance` près) |
| **Zone** | ce qu'une couche dessine : un cluster, ou un cluster réuni aux pixels antialiasés de son contour (B2) |
| **Couverture** | part d'un pixel couverte par sa zone (1 pour un pixel de zone, 0,5 à 1 pour un pixel de contour rattaché) |
| **Couche / layer** | une texture LR ; regroupe un ensemble de clusters |
| **Conflit** | deux zones qui ont besoin d'un même texel et sont affectées à la même couche : ce texel mélange leurs champs, les pixels des deux zones dans les cellules concernées sont mal décodés (B4) |
| **Distance** | distance euclidienne exacte (en pixels HR) du centre d'un texel à la frontière d'une couche, positive à l'intérieur (B3) |
| **Morceau de frontière** | segment unitaire séparant un pixel d'une couche du pixel le plus proche qui n'en fait pas partie, déplacé par la couverture d'un pixel antialiasé (B3) |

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
 ├─1. clusters                 tagCluster()                FillArea.cpp
 │     composantes 4-connexes de même couleur (tolérance 0 par défaut) ;
 │     id = ordre de découverte
 │     → std::vector<ClusterId> (unsigned), taille W×H
 │
 │  ├─2. couverture              extractCoverage()           Coverage.cpp
 │     pixels de contour (mélange de deux zones voisines) rattachés à la
 │     zone majoritaire ; → zoneIdHR (zones 0..Z−1) + coverageHR (0..255)
 ├─3. graphe de conflits       extractCellConflicts()      CellGraph.cpp + VTCluster.hpp
 │     sommet = zone, arc pondéré = pixels mal décodés si deux zones partageant
 │     un texel partagent une couche (modèle des cellules, B4)
 │     → ClusterGraph (vecteurs indexés par id de zone)
 │
 ├─4. affectation aux couches  extractLayers()             ExtractLayer.cpp
 │     DSATUR pondéré, puis recherche locale (déplacements et échanges) ;
 │     conflits de la dernière couche (opaque) coûtés quatre fois moins
 │     → std::vector<LayerId> layerOf (couche de chaque zone)
 │
 └─5. écriture des couches     splitBuffer()               SplitColorToLayer.cpp
       pour chaque couche : masque HR → deux transformées exactes (nearestFeature)
       → morceau de frontière de chaque pixel → distance exacte au centre du texel
       → RGB = couleur du pixel de couche le plus proche, A = 128 + pente × distance (8 bits)
```

Toutes les structures intermédiaires sont des `std::vector` locaux à `EncodeCDF`.
Seuls les buffers de sortie appartiennent à l'appelant. La bibliothèque ne fait
aucune allocation explicite et ne libère rien.

### Étape 1 — découpage en clusters (`tagCluster`, `FillArea.cpp`)

Les clusters sont découpés **sur la couleur** (ROADMAP B1) : deux pixels sont
dans le même cluster si leur couleur ne diffère de celle du pixel germe du
cluster que d'au plus `m_colourTolerance` sur chaque canal (0 par défaut :
égalité exacte des couleurs, adaptée aux images à palette). L'ancien découpage
sur la pseudo-luminance `(R + 2G + B) >> 2` quantifiée à 64 niveaux est
supprimé : il fusionnait deux couleurs différentes de même luminance (un rouge
et un vert), dont la frontière n'était plus codée que par l'interpolation des
couleurs RGB. Le canal alpha de l'entrée reste ignoré.

Le remplissage par segments est inchangé (voir étape 2) ; il compare
désormais les couleurs au germe au lieu de comparer une clé C8.

**Limite** : la tolérance s'apprécie par rapport au germe, pas entre pixels
voisins (ce n'est pas une relation d'équivalence) : deux pixels proches
peuvent être dans des clusters différents selon le germe. Avec une tolérance
nulle, les pixels antialiasés des contours, chacun d'une couleur intermédiaire,
forment autant de micro-clusters (c'est ce que traite B2).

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

### Étape 2 — pixels antialiasés et couverture (`extractCoverage`, `Coverage.cpp`)

ROADMAP B2. Les pixels intermédiaires d'un contour forment, avec le découpage
exact, autant de micro-clusters (28 141 clusters sur `patrick_star_512`). Ils
sont traités comme de la **couverture** :

1. Un cluster est **candidat** s'il est plus petit qu'un texel ou s'il n'a aucun
   pixel intérieur (pas de pixel dont les 4 voisins axiaux sont dans le
   cluster) : un contour, même long, est fin.
2. Pour un candidat, on cherche parmi ses voisins (8-connexité) la paire de
   zones (A, B) qui explique le mieux sa couleur comme un mélange
   `P = (1−t)·A + t·B` (moindres carrés, résidu maximal par canal). Le candidat
   est rattaché à A si `t ≤ 0,5`, à B sinon, avec la couverture `255·(1−t)` ou
   `255·t`, si le résidu est au plus `m_blendTolerance` (12 par défaut).
3. Les voisins non encore résolus servent d'extrémités : un contour flou est une
   chaîne de pixels intermédiaires, qui se résout de proche en proche (liste de
   travail : un candidat est réexaminé quand un voisin est rattaché). Quand
   tout est rattaché, la position `t` de chaque pixel est recalculée entre les
   deux zones finales, et le pixel revient à la zone dont il est majoritairement
   constitué.
4. Les zones sont numérotées dans l'ordre de découverte de leur cluster racine ;
   `coverageHR` vaut 255 pour les pixels de zone. Sur `patrick_star_512` :
   28 141 clusters → 693 zones (avant la règle des dégradés ci-dessous).
5. **Règle des dégradés** (décembre 2026). Un candidat n'est un pixel de contour
   que si les deux zones de la meilleure paire diffèrent de plus de
   `m_blendTolerance` sur un canal. Sinon c'est un niveau de dégradé (ou un
   pixel tramé), sans contour à antialiaser, et il rejoint **en pixels entiers**
   (couverture 255) la zone voisine de couleur la plus proche. Il en va de même
   d'un candidat qui n'est le mélange d'aucune paire (par exemple une seule zone
   voisine) mais reste à moins de `m_blendTolerance` d'une zone voisine.
   Auparavant, la couverture partielle d'un niveau déplaçait d'un demi-pixel la
   frontière des deux zones, et un niveau isolé restait une zone à part : une
   chaîne de niveaux finissait en zones plus fines qu'un texel, donc en trous.
   Mesuré avec `cdf_bench` (f = 4, N = 3) : `gradient_linear` passe de 33,6 % à
   0 % de trous (52,0 → 64,4 dB), `gradient_radial` de 9,0 % à 3,5 %, Patrick
   gagne 0,9 dB (1,85 % → 1,31 % de trous), `noise` perd un peu (15,8 % →
   16,5 % de trous). Le premier cas seul (paire proche) ne gagne presque rien et
   ajoute des trous ; c'est le second qui fait le gain. Sur `sprout` (banc de
   rendu, f = 2), les trous restants sont tous dans le dégradé radial des joues
   (87 avant, 89 après, déplacés). Test : `testGradientLevelsAreWholePixels`.
   Diagnostic et première version : Mistral Vibe ; reprise et mesures séparées
   des deux cas : Claude.

Limites : un trait fin d'une couleur située entre celles de ses deux voisins
est indistinguable d'un contour antialiasé et est absorbé (erreur de couleur au
plus `m_blendTolerance`) ; un mélange de trois zones (angle) ou un dégradé
large laisse des micro-clusters. À cette étape, les pixels rattachés sont
entièrement dans leur zone : la couverture n'est utilisée qu'à l'étape 5 (B3) ;
d'ici là, chaque contour est décalé d'au plus un demi-pixel vers l'extérieur.

**Alpha d'entrée** (§6.5) : le canal alpha est une couverture d'une couleur de
fond uniforme, `m_backgroundColour` (noir par défaut). Si l'image contient un
pixel non opaque, chaque pixel est composé sur cette couleur avant le
découpage ; un pixel semi-transparent a alors la couleur d'un mélange et suit le
traitement ci-dessus. Une image opaque n'est pas modifiée.

### Étape 3 — graphe de conflits (`extractCellConflicts`, `CellGraph.cpp`, `VTCluster.hpp`)

Le graphe suit le modèle des **cellules** du décodeur (ROADMAP G1). Une cellule
est le carré de pixels HR dont les centres sont compris entre quatre centres de
texels voisins ; le décodeur ne lit que ces quatre texels pour dessiner un pixel
(filtrage bilinéaire). Pour f = 4, la cellule d'indice p couvre les pixels
`4p + 2 … 4p + 5` en x (idem en y) ; les cellules du bord (`p = −1` et
`p = W_LR − 1`) sont rognées à l'image et lisent deux fois le texel de bord (le
sampler sature les coordonnées).

- **Texels d'une zone** : une zone présente dans une cellule a besoin des quatre
  texels de cette cellule, dans sa couche. L'ensemble des
  texels d'une zone est l'union de ceux des cellules où elle a un pixel (un
  pixel de contour compte pour sa zone, B2).
- **Arc** : deux zones sont liées quand leurs ensembles de texels se
  rencontrent : sur une couche partagée, ce texel mélangerait leurs champs de
  distance et leurs couleurs. **Poids** : pour chaque cellule, les pixels de
  chacune de ses zones sont mal décodés si une autre zone ayant besoin d'un des
  texels de la cellule partage sa couche ; le poids de l'arc est le nombre de
  ces pixels pour le couple, chaque pixel compté une fois. Les arcs sont
  symétriques : `addLink(a, b, n)` et `addLink(b, a, n)`.
- **Zones de même couleur** : elles ne sont pas liées. Sur une couche partagée,
  leurs champs fusionnent en un seul ensemble de pixels de la même couleur, qui
  se décode correctement. C'est ce qui permet à un damier de tenir dans deux
  couches et à une zone coupée en deux par un trait fin de revendiquer les deux
  côtés.
- Complexité : O(cellules × f² + Σ texels des zones + arcs) ; les zones d'une
  cellule et les zones ayant besoin d'un texel sont recueillies avec une marque
  par zone (O(1) par pixel et par consultation).

Le graphe (`VTCluster.hpp`) est un `std::vector<std::vector<VTLink>>` : une entrée
par id de zone, avec la liste de ses arcs triée par voisin. Les ids étant
consécutifs (0 à C−1), une zone isolée a une entrée vide.

`ExtractCluster.cpp` (ancien graphe par co-présence dans des blocs de tuiles
voisines, poids = nombre de cooccurrences) n'est plus appelé par le pipeline ;
il est conservé pour les tests unitaires §6.1 et §6.7.

### Étape 4 — affectation aux couches (`extractLayers`, `ExtractLayer.cpp`)

Coloration du graphe de conflits avec N couleurs (les couches), en trois temps
(ROADMAP B5) :

1. **DSATUR pondéré.** À chaque étape on place la zone non placée la plus
   contrainte : celle dont les voisines déjà placées occupent le plus de couches
   (saturation), puis celle dont les arcs vers des zones placées pèsent le plus
   lour, puis celle dont le poids total est le plus fort. La zone est placée sur la
   couche où la somme pondérée de ses conflits est minimale ; en cas d'égalité, la
   couche d'indice le plus faible. La file à priorité est « paresseuse » (une
   entrée obsolète est ignorée), le graphe reste petit après B2.
2. **Recherche locale.** Tant que le coût total baisse (32 passes au plus) : on
   déplace une zone vers une couche de moindre coût, sinon on l'échange avec une
   voisine placée sur une autre couche si l'échange baisse le coût. Les échanges
   sortent des minima locaux du DSATUR (test `testLayerAssignmentMinimisesConflictWeight` :
   8 au lieu de 20 sur un K4 privé d'un arc).
3. **Dernière couche à part.** Toujours opaque, elle donne une frontière floue
   (mélange des deux couleurs) et non un pixel faux quand deux de ses zones se
   partagent un texel : ses conflits sont coûtés `(_lastLayerDivisor = 4)` fois
   moins. Les zones en conflit inévitable vont donc s'y rassembler (le fond en
   premier, puisqu'il touche tout), et les conflits des couches avant, visibles,
   sont évités en priorité.

La valeur retournée est le **poids réel** (non divisé) des conflits restants,
chaque paire comptée une fois ; `sumOfConflicts()` fournit le dénominateur affiché
par le tester. Le résultat est `layerOf[zone]` (`LayerId`, 8 bits). Coût mesuré
avec le banc : `noise` ≈ 0,1 s, `patrick` ≈ 0,2 s par encodage.

Variantes mesurées et **écartées** (`cdf_bench`, forte erreur / trous / PSNR sur
`patrick`) :

- sans la remise à quatre de la dernière couche : 3,59 % / 2,38 % / 24,4 dB,
  contre 3,45 % / 1,85 % / 25,3 dB avec elle ;
- égalités de coût résolues vers la **dernière** couche (pour y envoyer les
  grandes zones) : `patrick` 3,26 % / 25,5 dB, mais les traits fins y vont aussi
  et `lines_diag` passe de 12,6 % / 18,5 dB à 15,6 % / 14,1 dB, `lines_h` de
  2,3 % à 3,1 % ;
- **occultation** (point 3 de B5, pixels recouverts par une couche avant opaque
  « indifférents » pour les couches arrière) : le masque `ignored` de
  `nearestFeature` est implémenté et testé, mais n'est pas utilisé par le
  pipeline. Avec les distances exactes de B3, les trous (`alpha < 128` sur toutes
  les couches) sont invisibles dans le shader (la dernière couche est opaque) :
  l'occultation ne fait que les supprimer, au prix d'une erreur forte et d'un
  PSNR dégradés (`patrick` 3,65 % / 0,14 % / 24,75 dB contre 3,45 % / 1,85 % /
  25,3 dB ; sur les contours fins d'un pixel, la zone qui obtient le pixel est
  celle qui rend sa couche opaque, pas la plus proche). Il est conservé pour le
  mode garanti (Phase 2), où un pixel « indifférent » peut servir de marge.

### Étape 5 — écriture d'une couche (`splitBuffer`, `SplitColorToLayer.cpp`, `DistanceField.cpp`)

Pour une couche (les zones dont `layerOf` vaut cet indice), en unités de pixels HR
(un pixel `p` couvre `[p, p+1)`, son centre est à `p + 0,5` ; le centre du texel
`(i, j)` est à `((i + 0,5)·f, (j + 0,5)·f)`, c'est-à-dire sur un coin de pixel pour
`f` pair) :

1. **Masque HR** : `inside[p]` vaut 1 pour les pixels de la couche, 0 ailleurs. Une
   couche vide retourne sans toucher au buffer, que l'appelant a initialisé.
2. **Transformées exactes** (`nearestFeature`, `DistanceField.cpp`) : transformée
   euclidienne exacte en temps linéaire (algorithme de Felzenszwalb et Huttenlocher,
   paraboles en une passe par direction) qui propage l'**indice** du pixel
   fonction le plus proche. Deux transformées par couche : pour chaque pixel
   intérieur, le pixel extérieur le plus proche (`nearestOutside`) ; pour chaque
   pixel extérieur, le pixel intérieur le plus proche (`nearestInside`). Pas de
   fonction (`kNoFeature`) si la couche remplit l'image ou est vide.
3. **Morceau de frontière de chaque pixel** `p` : le segment de longueur 1
   centré entre un pixel intérieur `a` et le pixel extérieur `b` le plus proche,
   orienté de `a` vers `b` (normale `n`). Un pixel intérieur `p` prend
   `b = nearestOutside[p]` et `a = nearestInside[b]` ; un pixel extérieur prend
   `a = nearestInside[p]` et `b = nearestOutside[a]`. Le morceau est donc toujours
   au bord de la couche, et un pixel éloigné du bord désigne le morceau qui se
   trouve au bord, dans sa direction. Deux pixels pleins le placent à mi-distance
   (le long de leur arête commune, ou sur leur coin commun pour une paire
   diagonale) ; un pixel antialiasé (couverture `c`, B2) le place à
   `(c − 128) / 254` pixel de son centre, vers l'autre côté, ce qui déplace la
   frontière à l'intérieur du pixel avec une précision inférieure au pixel.
4. **Distance au centre du texel** : parmi les morceaux des quatre pixels HR dont
   les centres encadrent le centre du texel (offsets `f/2 − 1` et `f/2` pour
   `f` pair), distance euclidienne au morceau le plus proche (projection bornée
   aux extrémités du segment), comptée séparément pour les pixels intérieurs et
   les pixels extérieurs. Le côté qui donne la distance la plus courte dit de
   quel côté du bord est le centre ; quand les deux côtés voient le même morceau
   (bord droit ou coin), la normale du morceau dit le côté, et un centre posé sur
   le morceau est à distance nulle.

```
alpha = 128 + m_alphaSlope × distance      (distance > 0 à l'intérieur), borné à [0, 255]
```

**alpha = 128 est exactement la frontière** ; la pente par défaut vaut 3 unités
d'alpha par pixel HR (12 par texel pour `f = 4`), à caler sur la bande
d'antialiasage du shader (§3). Il n'y a plus de biais `+2` : le `TODO` de
l'auteur (« avg could be an error ») est traité avec la §6.4.

**Limite d'échantillonnage** (R1 du ROADMAP, `d ≥ f`) : la distance est mesurée aux
seuls centres des texels, qui sont des coins de pixel. Une forme plus fine que `f`
pixels peut ne contenir aucun centre de texel : un trait horizontal d'un pixel ne
donne au mieux qu'un alpha de 128 sur les texels qui l'encadrent, un trait à 45°
d'au plus quatre pixels (largeur perpendiculaire 2,83) n'en contient aucun dans la
phase du corpus. Ces texels sortent à 128 pile, et le filtrage bilinéaire les fait
tomber sous le seuil dès qu'un texel voisin est plus bas : le décodeur les compte
comme des trous (§3). L'ancien biais `+2` revendait 0,67 pixel à l'extérieur du
trait et masquait ce phénomène au prix de traits plus épais que l'original.

**RGB** = moyenne des couleurs des pixels `nearestInside` des quatre pixels
encadrants, c'est-à-dire de pixels qui **appartiennent** à la couche. La couleur
n'est donc jamais mélangée avec l'arrière-plan : seul l'alpha encode la couverture.
Elle peut en revanche mélanger deux zones différentes d'une même couche si les
quatre pixels n'ont pas le même plus proche pixel de couche. Un texel éloigné de
tout pixel de la couche garde la couleur du pixel de couche le plus proche (champ
saturé) avec un alpha nul.

### Contrat de l'API publique (`CDFLibrary.h`)

- `EncodeCDF(result, config, outputData, inputData, callback, userData)`.
- Contrôles effectués : `out ≤ in`, `out` divise `in` (facteur entier, indépendant
  en x et y), `config.m_layer ≤ CDF_MAX_LAYERS` (8), les `m_layer` premiers buffers
  non nuls.
- Contrôles **absents** : `m_layer == 0`, dimensions nulles, buffer d'entrée nul
  (`_inputData.m_bufferRGBA8`) et taille des buffers (voir §6).
- `EncodeConfiguration` contient `m_layer`, `m_colourTolerance` (tolérance de
  couleur d'un cluster, 0 par défaut, B1), `m_blendTolerance` (résidu maximal d'un
  pixel de contour, 12 par défaut, B2), `m_backgroundColour` (couleur dont
  l'alpha d'entrée est une couverture, noir par défaut, B2) et `m_alphaSlope`
  (pente de l'alpha, en unités d'alpha par pixel HR, 3 par défaut, B3) ; le facteur de
  réduction est implicite dans les dimensions de `OutputData`.
- `EncodeEvent_C8` est toujours émis, après le découpage en clusters : la carte de
  pseudo-luminance qu'il annonçait n'existe plus (B1).
- `EncodeResult::m_msg` est une chaîne littérale (typée `char*` non const) ou `NULL`.
- Le callback reçoit `EncodeEvent_C8` et `EncodeEvent_ClusterId` comme simples
  notifications d'avancement ; **aucune donnée n'y est attachée** (voir §5).

---

## 3. Décodage côté GPU (démo `docs/WebGL_Quad.html`)

Les N textures sont échantillonnées en filtrage linéaire : c'est l'interpolation
de l'alpha qui replace la frontière entre les texels. Le shader composite de
l'arrière vers l'avant :

```glsl
// bande d'antialiasing d'un pixel de large, centrée sur la frontière (alpha 0.5)
float layerWeight(float a) {
    float width = max(max(abs(dFdx(a)), abs(dFdy(a))), 1.0 / 255.0);
    return clamp((a - (0.5 - 0.5 * width)) / width, 0.0, 1.0);
}
vec4 c = vec4(color[N-1].rgb, 1.0);
for k = N-2 .. 0:
    c = mix(c, vec4(color[k].rgb, 1.0), layerWeight(color[k].a));
```

**Bande d'antialiasing (ROADMAP B6).** L'alpha est une distance signée
(128 = frontière, pente connue depuis B3). La largeur de la bande est le gradient
à l'écran de l'alpha, `max(|dFdx|, |dFdy|)`, donc un pixel de large quel que soit le
zoom : net quel que soit le zoom, là où l'ancienne bande fixe de 3 pas d'alpha
(125 → 128) faisait quelques pixels à zoom 1, moins d'un pixel en zoom arrière
(crénelage) et une large bande floue en zoom avant. `fwidth()`
proprement dit somme les deux dérivées et surestime le gradient jusqu'à √2 sur les
arêtes diagonales : mesuré sur le corpus à zoom 1, la somme donne 5,9 % d'erreur
forte et 21,3 dB sur `checker8` contre 2,9 % et 28,3 dB avec le maximum. Dans une
zone plate le gradient est nul : la bande se réduit à un pas d'alpha (1/255) et un
alpha de 128 pèse toujours une moitié. La réplique logicielle du banc
(`tests/Decoder.cpp`) calcule les mêmes dérivées par différences avant entre
pixels voisins et reste synchronisée avec le shader (test
`testDecoderBandFollowsTheGradient`).

Une couche dont l'alpha est sous le seuil est transparente et laisse voir la couche
en dessous : c'est l'effet « cascade ». La dernière couche est toujours affichée en
opaque, quel que soit son alpha : un pixel qu'aucune couche ne couvre (un « trou »
d'encodage, alpha < 128 partout) prend la couleur RGB de la dernière couche. La
case à cocher « Pixels without layer in magenta » (`uniform u_showHoles`) les
affiche en magenta, pour le diagnostic ; le banc les compte comme « sans couche ».

Le shader a besoin de l'extension `OES_standard_derivatives` (WebGL 1) : la page
la demande après la création du contexte et affiche un message si elle est
absente. **Vérifié uniquement par la réplique logicielle** : le shader n'a pas été
compilé ni affiché dans un navigateur lors de cette modification.

**Limite mesurée.** Une zone plus fine qu'un texel (trait de un à quatre pixels
en diagonale) n'atteint jamais un alpha de 128 sur sa propre couche : son centre
est à moins d'un demi-pixel de ses deux bords. L'ancienne bande, placée en
dessous du seuil, dessinait ces texels en plein ; la bande centrée leur donne un
poids d'une moitié et les traits fins de `lines_diag` passent du noir au gris
(56 % → 96 % des pixels noirs du trait en erreur forte, 18,5 → 14,5 dB). C'est
une limite de l'encodeur (ROADMAP R1 : l'alpha d'un trait fin devrait traduire
sa couverture, non sa distance aux bords), que le décodeur ne peut pas corriger :
il ne distingue pas « frontière au centre du texel » de « trait fin couvrant le
centre ».

Les textures `patrick_star-N.png` du dépôt sont produites par `CDFTester` actuel
(`--factor 2 --layers 3` sur la référence 512×512, converties en PNG) : elles
sont dans le même sens que l'image de référence (mesuré : le décodage logiciel des
trois couches donne 24,8 dB contre `patrick_star_512.png`, 10,2 dB en miroir).
Deux pièges de la conversion TGA → PNG :
* les TGA écrits par `CDFTester` sont non compressés à 32 bits, octets en ordre
  BGRA (descripteur `0x28` : 8 bits d'alpha, de haut en bas) ; il faut un lecteur
  TGA conforme, qui remet les canaux en RGB. Lire les octets bruts comme du RGBA
  échange le rouge et le bleu (peau rose en bleu, short vert en cyan : c'est le
  défaut qu'avait la régénération du 13 décembre 2026) ;
* le shader échantillonne en `(1-s, 1-t)`, et ce n'est pas une compensation des
  textures. `1-s` : `J3DIMatrix4.ortho()` (`J3DIMath.js`) pose
  `m11 = 2/(left-right)`, soit -1 au lieu de +1 ; la projection de la démo inverse
  donc l'axe x du quad (son `m22 = 2/(top-bottom)` est correct, y n'est pas
  inversé). `1-t` : `texImage2D` range la première ligne de l'image en `t = 0`,
  alors que le quad a `t = 1` en haut du canvas. Pousser la référence elle-même
  dans ce pipeline avec `(1-s, 1-t)` la restitue droite ; avec `(s, 1-t)` elle
  est miroirée horizontalement. Les textures d'avant le 13 décembre 2026 étaient
  elles aussi droites (24,8 à 25,5 dB droites, 10 dB en miroir) : l'ancien
  `(1-s, 1-t)` était déjà juste. La page plein écran chargeait par erreur
  `g.orhtoMatrix` (indéfini, donc identité, sans inversion de x) : son
  `(s, 1-t)` était juste pour cette raison ; elle charge maintenant l'ortho et
  échantillonne comme l'autre page.

Les pages WebGL ne marchent pas ouvertes en `file://` : les navigateurs refusent
d'envoyer à WebGL une image locale (origine différente). Il faut les servir en
HTTP, par exemple `python3 -m http.server 8000 --bind 127.0.0.1 -d docs` puis
`http://127.0.0.1:8000/`.

Le banc de rendu `tools/render_check.py` vérifie cette chaîne sans navigateur
ouvert. Il encode l'image (`CDFTester`, 3 couches), ouvre
`WebGL_Quad.html?capture&layers=...` dans Chrome sans fenêtre (WebGL logiciel
SwiftShader, mêmes pixels sur toutes les machines) et lit l'image du canvas
(`toDataURL`, écrite dans `<pre id="capture">` et récupérée par `--dump-dom`).
Il la compare à la référence composée sur fond noir et aux autres rendus donnés
(SVG, PNG) : PSNR, pixels faux de plus de 32, pixels sans couche (`?holes`), et
PSNR des variantes miroir x, miroir y, rotation 180° et rouge/bleu échangés.
Si une variante colle mieux que l'image droite, le banc échoue : c'est le défaut
du 13 décembre 2026, qu'il détecte (17,6 dB droit contre 33,1 dB en miroir x).
L'image de test est `docs/sprout.svg`, un personnage original, asymétrique pour
que les miroirs se voient, qui réunit aplats, contours épais, traits de 1 px,
points plus fins qu'un texel, angles vifs et deux dégradés. `ctest` lance le banc
(`cdf_render_check`, seuil 28 dB) quand Python 3 et Chrome ou Chromium sont
présents.

Le fond est blanc dans les trois panneaux. Les pixels transparents de la
référence sont une couverture de la couleur de fond de l'encodeur
(`EncodeConfiguration::m_backgroundColour`, noir par défaut), que `CDFTester`
expose par `--background R,G,B`. Le banc encode et compare sur blanc par défaut
(`--background`, à donner aussi avec `--textures` pour des couches encodées sur
une autre couleur). Sur blanc, `sprout` donne 30,8 dB contre 33,1 dB sur noir :
ses contours sombres, et donc leurs erreurs d'antialiasing, ressortent davantage.
La page pose un fond blanc derrière les images et efface le canvas en blanc ; les
couches `patrick_star-N.png` doivent être encodées sur blanc pour s'y accorder.

Les trois panneaux (WebGL, PNG, SVG) sont des carrés de même taille, calculée une
fois par `layoutPanels()` : le plus grand carré qui tient dans une colonne (table
en `table-layout: fixed`, bordure de 2 px déduite) et dans la fenêtre. La taille
en pixels du canvas est sa taille affichée multipliée par le rapport de pixels de
l'appareil : la texture carrée n'est jamais étirée. Le SVG fait 309×416 ; il est
étiré au carré (`object-fit: fill`), comme le PNG de référence et les couches qui
en sont tirées, pour que le personnage ait la même taille et le même ratio dans
les trois panneaux. Les paramètres `?png=` et `?svg=` remplacent les images de
ces deux panneaux (vérification de la mise en page sur une autre image).

Le zoom est commun aux trois panneaux. Une seule instance de jquery.panzoom
(posée sur le panneau PNG, option `$set`) déplace et zoome les deux images ; le
panneau WebGL lit sa matrice `matrix(S, 0, 0, S, X, Y)` à chaque image
(`currentView()`) et l'applique dans la matrice modèle-vue : `x' = S x + 2X/taille`,
`y' = S y - 2Y/taille`, avec le signe de `m11` de l'ortho pour x. Le CDF est
donc rendu net à toutes les échelles, au lieu d'être agrandi par le CSS. Boutons
(×1,25 autour du centre), curseur, molette (autour du pointeur) et glisser
marchent sur les trois panneaux ; chaque panneau découpe l'image zoomée dans son
cadre (`.view`). `?view=S,X,Y` donne le zoom de départ, aussi en mode capture
(vérifié contre la référence transformée comme en CSS : 28,7 dB à ×4, moins de
8,1 dB en miroir).

---

## 4. Chaîne de build

Deux chaînes de build coexistent, avec la même liste de sources pour la bibliothèque
(`CDFLibrary.cpp`, `Coverage.cpp`, `DistanceField.cpp`, `ExtractCluster.cpp`,
`ExtractLayer.cpp`, `FillArea.cpp`, `SplitColorToLayer.cpp`, `CellGraph.cpp`,
`Verify.cpp`, `CellSolver.cpp`, `Correction.cpp`) et pour le tester (`CDFTester.cpp`,
`DumpBuffer.cpp`). CMake construit en plus `cdf_verify` (outils du mode garanti,
§7).

**CMake (Linux, macOS, Windows)** :

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/CDFTester image.tga      # écrit out-0.tga, out-1.tga, out-2.tga (--factor f, --layers N)
```

L'option `CDF_BUILD_TESTER` (activée par défaut) contrôle la construction du tester.
C++11 requis. Les tests ont besoin de zlib (`find_package(ZLIB)`), pour le lecteur
PNG du banc ; la bibliothèque et le tester n'ont aucune dépendance. Pas d'en-tête précompilé : `stdafx.h` est inclus en tête de chaque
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
(empreinte des couches et métriques). Le corpus est synthétique (`Image.cpp`) :
formes simples et cas pièges, puis rendus de type vectoriel (deux couleurs, traits
épais, antialiasés par suréchantillonnage 4×4) et cas hors contrat (dégradés). Il
est complété par `docs/patrick_star_512.png`, l'image de référence du projet
(tracé vectoriel `patrick_star.svg` rastérisé une fois en 512×512), dans les deux
orientations. Aucune image de test n'est stockée en TGA : le banc lit lui-même les
PNG (`tests/PNG.cpp`, 8 bits par canal, sans entrelacement) et accepte un PNG ou un
TGA en ligne de commande.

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
(`ctest`, `cdf_unit_tests`, `cdf_tester_*`). Les points **4, 5 et 6 sont traités**
par la phase 1 (B3, B2, B2) ; le point 4 laisse une contre-partie mesurée, les
zones plus fines qu'un texel (Étape 5 et §3).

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
   **Traité (B3)** : distance euclidienne exacte au centre du texel, frontière
   placée par la couverture (Étape 5), `+2` supprimé. Contre-partie mesurée : les
   texels d'une forme plus fine que `f` ne sont plus revendiqués par le biais, le
   taux de trous du corpus monte (Mesure sur le corpus).
5. **Alpha d'entrée ignoré** : l'antialiasing de l'image source n'est pas exploité
   (il engendre des micro-clusters) et la transparence n'est pas gérée.
   **Traité (B2)** : l'alpha est une couverture de `m_backgroundColour`, les
   pixels sont composés sur cette couleur avant le découpage, et les pixels
   intermédiaires (antialiasés ou semi-transparents) sont rattachés à leur zone
   majoritaire avec une couverture (`testInputAlphaIsCoverage`).
6. **Micro-clusters** : aucun filtre ne fusionne les clusters plus petits qu'une
   tuile ; ils génèrent des conflits artificiels et encombrent le graphe.
   **Traité (B2)** : les pixels de contour sont rattachés à leur zone
   (`extractCoverage`) ; sur `patrick`, 28 141 clusters deviennent 693 zones
   (`testAntialiasedPixelsAsCoverage`).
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
    les fichiers produits se lisent en miroir horizontal. Les textures actuelles
    de la démo (descripteur `0x28`, écrit dans l'ordre du buffer) sont droites ;
    le `(1-s, 1-t)` de son shader compense l'ortho de J3DI, pas les textures.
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
| `disk` | 0,29 % | 0,00 % | 0,00 % | 31,16 dB |
| `flag` | 0,00 % | 0,00 % | 0,00 % | > 99 dB |
| `checker8` | 2,93 % | 0,00 % | 0,00 % | 28,33 dB |
| `lines_h` | 1,56 % | 0,00 % | 0,00 % | 25,02 dB |
| `lines_diag` | 15,14 % | 0,00 % | 0,00 % | 14,48 dB |
| `cross_texel, cross_cell` | 0,01 % | 0,00 % | 0,00 % | 53,0 / 52,4 dB |
| `same_luma` (trois bandes de même luminance) | 0,00 % | 0,00 % | 0,00 % | > 99 dB |
| `two_colours` (bande diagonale de 24 px) | 0,36 % | 0,00 % | 0,00 % | 31,62 dB |
| `thick_strokes` (visage, traits de 10 à 12 px) | 0,42 % | 0,00 % | 0,29 % | 33,63 dB |
| `gradient_linear`, `gradient_radial` (hors contrat) | 0,00 % | 0,00 % | 33,6 % / 9,1 % | 52,0 / 50,0 dB |
| `wheel5` | 1,18 % | 0,00 % | 0,00 % | 28,43 dB |
| `rings` | 4,68 % | 0,00 % | 0,00 % | 24,99 dB |
| `noise` | 59,37 % | 0,00 % | 15,81 % | 10,01 dB |
| `patrick` | 3,16 % | 0,19 % | 1,85 % | 24,68 dB |
| `patrick_flipped` | 2,80 % | 0,14 % | 1,78 % | 25,08 dB |
Sur `patrick`, par couleur exacte de la source :

| Couleur de référence | Surface | Forte erreur | Dont sans couche |
|---|---|---|---|
| noir (0, 0, 0) : fond et traits | 51,8 % | 0,9 % | 0,3 % |
| rose (252, 136, 111) : corps | 26,8 % | 0,0 % | 0,0 % |
| vert (178, 219, 31) : short | 5,1 % | 0,1 % | 0,1 % |
| blanc (255, 255, 255) | 1,7 % | 1,6 % | 0,2 % |
| violet (115, 82, 163) | 1,5 % | 0,0 % | 0,0 % |
| rouge foncé (125, 11, 1) | 0,9 % | 0,0 % | 0,0 % |
| autres couleurs (pixels de contour) | 12,2 % | 21,7 % | 13,8 % |
Faits mesurés :

- Les dégradés ne produisent aucune erreur forte : l'interpolation bilinéaire des
  couleurs reproduit un dégradé. En revanche la mesure « sans couche » y est élevée
  (33,6 % pour le dégradé linéaire) : sans zone de couleur constante, l'encodeur ne
  trouve pas de propriétaire stable pour les texels, même si le résultat visuel est
  correct. Les dégradés restent hors contrat.

- Les zones de couleur unie sont reproduites à moins de 0,2 % près (1,6 % pour
  le blanc, qui n'occupe que des traits fins) ; l'essentiel des erreurs de
  `patrick` se trouve sur les 12 % de pixels qui n'ont pas la couleur d'une zone,
  c'est-à-dire les pixels intermédiaires des contours (21,7 % d'erreur forte
  contre 30,9 % avant la phase 1). Le décodage à seuil dur ne pouvait pas les
  reproduire : leur couleur est un mélange, que la bande d'antialiasing centrée
  (B6) restitue en partie.
- La mesure « hors bande » sous-estime l'erreur des traits fins : un trait de un à
  quatre pixels est entièrement dans la bande, puisque chacun de ses pixels touche
  une autre couleur. Sur `lines_h`, 40 % des pixels noirs du trait sont en erreur
  forte alors que la mesure hors bande vaut 0 % ; sur `lines_diag` (traits à 45°,
  plus fins que le texel en travers), 96 %.
- L'orientation de lecture change le résultat (`patrick` et `patrick_flipped`) :
  l'affectation aux couches dépend de l'ordre de découverte des zones et du graphe
  de conflits, qui dépend de l'ordre de parcours des cellules.
- Le damier de deux texels est maintenant reproduit (2,9 %, 28,3 dB : ses texels
  sont partagés entre deux zones et la bande centrée en fait un mélange). Le bruit
  reste hors de portée du mode actuel, comme prévu par la ROADMAP (contrat R2).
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
`tools/cdf_verify.cpp` (outil). `cdf_verify image.tga|image.png|image.png --factor 4 --layers 3 --d 5.66
--K 2 [--map carte.tga] [--list-zones] [--strict]` vérifie les règles R1 (taille des
détails, ouverture morphologique discrète sur un réseau à quart de pixel) et R2
(densité des fenêtres de texel) sur les zones de l'image, écrit la carte des
violations et un rapport avec les réglages qui suffisent (`d_min`, `K_min`).
Linéaire, indépendant de tout encodage. La segmentation des zones est celle
des étapes 1–2 ci-dessus (B1 et B2, `segmentZones`) ; les rapports du corpus
(`docs/guaranteed_mode.md`, §9) ont été mesurés avant cette substitution et sont
à relancer. Un test `ctest` (`cdf_verify_patrick`) lance l'outil
sur `docs/patrick_star_512.png`.

**Solveur exact (G4)** : `CDFLibrary/src/CellSolver.{hpp,cpp}` (bibliothèque,
sans outil en ligne de commande à ce stade). À partir d'une carte de zones et
d'une affectation initiale des zones aux couches (le glouton `extractLayers` via
`greedyLayerOf`, qui ignore la recherche locale de B5), il construit le modèle de cellules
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
`patrick_star_512.png` est réduit à 4 zones) ; les tests unitaires
(`testCorrectionThinLine`, `testCorrectionSolverAndDensity`) portent sur des cas
construits. Non fait : masque de priorité, déplacement de jonction, encodage de
l'image corrigée (G7, dépend de B3). Détails dans `docs/guaranteed_mode.md`, §12.
