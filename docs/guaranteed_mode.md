# Mode garanti : modèle formel, contrat, vérificateur et solveur

> **État après la fusion des phases 1 et 2.** Le vérificateur et le solveur
> travaillent désormais sur les zones réelles de l'encodeur (B1 : découpage sur la
> couleur ; B2 : pixels antialiasés rattachés à leur zone majoritaire), via
> `segmentZones`. Les rapports chiffrés des §9 et §12 ont été mesurés avant la
> fusion, sur la segmentation provisoire par pseudo-luminance (13 556 micro-zones
> sur `patrick_star_512.png`, contre 693 aujourd'hui) : ils restent valables comme
> illustration de la méthode mais sont à relancer. À titre de repère, avec les
> zones actuelles, `patrick` compte 693 zones, 9,4 % de pixels trop fins pour
> d = 5,66 et 17,4 % de fenêtres trop denses pour K = 2 (12 zones au plus dans une
> fenêtre) : le contrat y est violé, comme attendu d'une image non préparée.

Ce document décrit le **mode garanti** de la ROADMAP (phase 2, points G1 à G5) tel
qu'il est modélisé et implémenté. Il complète
[ARCHITECTURE.md](../ARCHITECTURE.md) (pipeline du mode « au mieux ») et ne le
remplace pas : les conventions de grille ci-dessous sont celles du décodeur de la
démo (`docs/WebGL_Quad.html`) et du banc de mesure (`tests/Decoder.cpp`).

Vocabulaire commun : HR (image source), f (facteur de réduction, entier, identique
en x et y dans ce document), N (nombre de couches), texel, cellule, fenêtre de
texel (voir ROADMAP). Termes ajoutés ici : **zone** (région connexe d'une seule
couleur ; aujourd'hui un cluster de pseudo-luminance, demain une zone B1/B2),
**propriétaire** d'un texel, **texel actif**, **cellule uniforme / mixte /
desservie**.

Le document est écrit pour être implémenté : chaque définition discrète est
suivie de la façon dont le vérificateur (`cdf_verify`) et le solveur
(`CellSolver`) l'évaluent.

---

## 1. Grille : texels, cellules, fenêtres

Les coordonnées sont en pixels HR, origine en haut à gauche. Le pixel `(x, y)`
a son centre en `(x + ½, y + ½)`. L'image a `W × H` pixels, la sortie `w × h`
texels avec `w = W / f` et `h = H / f`.

**Texel.** Le texel `(i, j)` a son centre en `((i + ½) f, (j + ½) f)`. Pour
`f = 4`, c'est le coin commun aux pixels `4i + 1` et `4i + 2` : le centre du texel
tombe sur un coin de pixel, jamais au centre d'un pixel. Dans chaque couche, le
texel porte une couleur RGB et un alpha.

**Cellule.** La cellule `(i, j)` est le carré délimité par les centres des texels
`(i, j)`, `(i + 1, j)`, `(i, j + 1)` et `(i + 1, j + 1)` : les pixels
`x ∈ [i f + f/2, (i + 1) f + f/2)`, `y ∈ [j f + f/2, (j + 1) f + f/2)` (pour
`f = 4` : pixels `4i + 2 … 4i + 5`). Les quatre texels sont ses **coins**. Tout
point d'une cellule est décodé, dans chaque couche, à partir de ces quatre texels
seulement (interpolation bilinéaire) : c'est la propriété qui justifie le modèle.

**Bandes de bord.** Le décodeur échantillonne à la coordonnée
`u = (x + ½) / f − ½`, bornée à `[0, w − 1]`. Pour `f = 4`, les pixels `x = 0`
et `x = 1` donnent `u < 0`, borné à `0` : ils sont **répliqués** depuis la
colonne de texels `0` (interpolée verticalement entre les rangées `j` et `j + 1`).
Symétriquement à droite, en haut et en bas. On modélise donc ces bandes de
largeur `f/2` comme des **cellules de bord** `(−1, j)` et `(w − 1, j)` (et en
vertical), dont deux coins sont le même texel. Avec elles, la grille compte
`(w + 1) × (h + 1)` cellules qui recouvrent exactement l'image.

**Fenêtre d'un texel.** La fenêtre du texel `(i, j)` est l'union des quatre
cellules qui l'ont pour coin : les pixels `x ∈ [i f − f/2, i f + 3f/2)`,
`y ∈ [j f − f/2, j f + 3f/2)`, bornés à l'image, soit `2f × 2f` pixels (`8 × 8`
pour `f = 4`).

**Zone présente.** Une zone `Z` est **présente** dans une cellule `C` — notée
`Z ∈ S(C)` — si au moins un pixel de `C` appartient à `Z`. Les ensembles `S(C)`
se calculent en balayant chaque pixel une fois.

---

## 2. Champs de distance, valeur d'un texel, texels actifs

**Champ d'une zone.** Pour une zone `Z`, `D_Z(p)` est la distance signée du
point `p` à la frontière de `Z`, en pixels HR, **positive à l'intérieur** de `Z`,
nulle sur la frontière (le milieu entre un pixel de `Z` et un pixel d'une autre
zone). C'est la quantité que calcule l'étape 5 de l'encodeur (aujourd'hui en
Chamfer 3/4, demain exacte avec B3).

**Valeur d'un texel.** Dans la couche `k`, le texel `t` a un **propriétaire**
`owner(k, t)` : une zone, ou personne (`∅`). Sa valeur est

- si `owner(k, t) = Z` : `alpha = encode(D_Z(centre de t))`, `RGB = couleur de Z` ;
- si `owner(k, t) = ∅` : `alpha = 0`, `RGB` libre (jamais affiché hors de la
  bande d'antialiasing, voir §4) ;
- dans la **dernière couche** (`k = N − 1`), l'alpha n'est pas lu par le shader :
  le texel est opaque. Sa couleur est celle de son propriétaire ; si `∅`, elle
  est choisie parmi les zones voisines (politique cosmétique, fixée avec l'écriture
  des couches, voir §8).

`encode` est la pente de l'encodeur : `alpha = 128 + pente × D` (aujourd'hui
`pente = 3` unités d'alpha par pixel, plus le biais `+2` de §6.4). Le shader
compose de l'avant vers l'arrière avec le poids
`w = clamp((alpha − 125) / 3, 0, 1)` : une couche est **opaque** en un point si
`alpha ≥ 128`, **transparente** si `alpha < 125`, partielle entre les deux.

**Bande d'antialiasing.** La bande d'antialiasing d'une image est l'ensemble des
pixels dont le centre est à distance `≤ β + ½` de la frontière d'une zone. `β`
est le **rayon d'activité**, ci-dessous. C'est la zone où le décodage est
autorisé à mélanger deux couleurs. (Le banc de mesure `cdf_bench` exclut une
bande plus étroite — un pixel de chaque côté d'un changement de couleur — ;
c'est une convention de mesure, pas celle du modèle.)

**Texel actif.** Le texel `t` est **actif** pour la zone `Z` si
`D_Z(centre de t) ≥ −β`, c'est-à-dire si `t` est dans `Z` ou à moins de `β`
pixels à l'extérieur. `β` est la distance à laquelle la couche de `Z` devient
transparente au shader : `β = (128 − 125) / pente`. Avec la pente actuelle,
`β = 1` pixel (ou `5/3` si l'on tient compte du biais `+2`). Le modèle laisse
`β` en paramètre ; il sera recalé avec B3 (pente exacte) et B6 (bande `fwidth`).

Le fait important, qui se démontre avec la seule convexité de l'interpolation
bilinéaire : **la valeur interpolée d'une cellule est bornée par ses quatre
coins**. Donc si les quatre coins d'une cellule sont inactifs dans une couche
(`alpha < 125`), la couche est transparente dans toute la cellule, quelle que
soit la géométrie des zones.

---

## 3. Propriété et conditions d'une cellule

Dans une cellule `C`, pour la couche `k`, on note `O(C, k)` l'ensemble des
propriétaires non vides de ses coins. Un texel **n'est propriété que s'il est
actif pour son propriétaire** : un texel inactif est transparent pour toutes
les zones, quelle que soit sa valeur, et appartient à personne (`owner = ∅`).
C'est la convention de la représentation (§8) : elle est nécessaire, car deux
cellules voisines uniformes de deux zones absentes distinctes dans la même
couche (donc transparentes toutes deux) partagent un texel inactif pour ces
deux zones, et chacune doit pouvoir le compter comme « sans autre zone ». La
couche `k` est, dans `C` :

- **uniforme** de zone `Z` si `O(C, k) = {Z}` (aucun coin n'appartient à une
  autre zone) et si tout coin actif pour `Z` a `owner = Z` ; les coins
  inactifs pour `Z` sont libres (`owner = Z` ou `∅`, le texel est transparent
  pour `Z` de toute façon) ;
- **vide** si les quatre coins ont `owner = ∅` ;
- **mixte** dans tous les autres cas (deux propriétaires distincts, ou un
  propriétaire avec un coin actif pour lui laissé à `∅`).

**Limite connue (couleur des texels inactifs).** Le modèle garantit le champ
(alpha) et l'interdiction de mélanger deux champs dans une cellule ; il ne fixe
pas la couleur RGB d'un texel inactif partagé par deux cellules uniformes de
zones différentes. Cette couleur n'intervient que par interpolation, avec un
poids faible, dans les pixels de la bande antialiasing de la cellule ; B2
(recouvrement) et l'écriture des textures (G7) devront la choisir (la couleur
locale du pixel sous le texel est le choix naturel, c'est ce que fait
l'encodeur actuel).

Une zone `Z ∈ S(C)` est **desservie** dans `C` par la couche `k` si la couche
`k` est uniforme de zone `Z` dans `C`. La zone est desservie **à l'avant** si
`k < N − 1`.

Les quatre conditions du ROADMAP (G1) se réécrivent ainsi.

**(a) Propriété.** Toute zone présente dans `C` est desservie par une couche :

> `∀ Z ∈ S(C), ∃ k : la couche k est uniforme de zone Z dans C.`

Une couche uniforme de `Z` affiche, dans `C`, une interpolation bilinéaire du
seul champ `D_Z` et de la seule couleur de `Z` : c'est la couche qui redessine
`Z`. Une couche mixte mélange deux champs ou deux couleurs et n'a de sens que
là où elle est transparente (condition d).

**(b) Forme.** La couche `k` est uniforme de `Z` dans `C` et au moins un coin
est actif pour `Z` : l'interpolation bilinéaire de `D_Z` à partir des quatre coins
doit approcher `D_Z` lui-même là où ce champ décide de la couleur. Précisément,
pour tout pixel `p` de `C` tel que `|D_Z(p)| ≤ β + ½` ou `|bilin(p)| ≤ β + ½`
(la bande d'antialiasing, où l'alpha n'est pas saturé) :

> `| bilin(D_Z aux quatre coins de C, p) − D_Z(p) | ≤ ½ pixel.`

Hors de la bande, la couche est opaque ou transparente quelle que soit la
valeur du champ : l'écart n'y a pas d'effet. C'est le cas des bandes de bord,
où le décodeur réplique la colonne de texels 0 : le champ y est celui de
`x = f/2`, décalé de jusqu'à 2 pixels, sans conséquence tant que la frontière
est loin. C'est la traduction exacte de « un seul bord, à peu près droit » :
la condition porte sur le champ, pas sur la géométrie, et elle est
vérifiable numériquement pour chaque couple (cellule, zone). Elle ne dépend
pas de l'affectation des couches, seulement de la forme de `Z` autour de `C`.
Si aucun coin n'est actif, la condition est vide (couche transparente dans
`C`, §2).

**(c) Couverture.** La dernière couche est toujours visible là où aucune couche
avant n'est opaque. Dans `C`, soit elle desservie une zone présente à l'avant :

> `la dernière couche est uniforme dans C d'une zone de S(C)`,
> `ou bien toute zone de S(C) est desservie à l'avant par une couche k < N − 1`.

Dans le second cas, les pixels de `C` hors bande sont tous couverts par la
couche de leur propre zone ; la dernière couche n'y apparaît pas. Une dernière
couche mixte ou uniforme d'une zone absente de `C` est permise **seulement** dans
ce second cas : sa couleur n'apparaît alors que dans la bande.

**(d) Transparence des couches mixtes.** Pour toute couche `k < N − 1` non
uniforme dans `C` :

> `C n'a aucun coin propriété et actif pour son propriétaire.`

Avec la convention « propriété ⇒ actif », (d) revient à : une couche avant non
uniforme n'a aucun coin propriété. Un coin `∅` est inactif par construction
(`alpha = 0`). La condition (d)
n'est pas une contrainte sur la géométrie mais sur l'affectation : elle impose
que les coins actifs d'une zone, dans une couche, viennent toujours par blocs
`3 × 3` (les quatre cellules qui partagent un texel actif sont toutes uniformes
de la même zone dans la même couche). C'est ce qui interdit à une couche de
servir deux zones différentes dans deux cellules voisines lorsque le texel
partagé est actif pour l'une d'elles, et ce qui autorise en revanche une couche
à servir deux zones éloignées (le drapeau italien tient dans deux couches).

**(e) Un seul propriétaire.** `owner(k, t)` est une fonction : pour chaque texel
et chaque couche, un seul propriétaire. C'est une propriété de la représentation
choisie au §8, pas une contrainte à vérifier.

Une **solution** est une affectation `owner(k, t)` qui satisfait (a), (c) et (d)
dans toutes les cellules ; elle est **exacte** si de plus (b) est satisfaite pour
toutes les cellules uniformes à coins actifs.

---

## 4. Garantie

**Théorème.** Soit une solution exacte. Tout pixel `p` hors de la bande
d'antialiasing est décodé avec la couleur de sa zone.

*Esquisse.* Soit `Z` la zone de `p`, `C` sa cellule et `k` une couche qui
dessert `Z` dans `C` (condition a). La couche `k` est uniforme de `Z` dans `C` ;
`p` est à plus de `β + ½` pixels de la frontière de `Z`, donc `D_Z(p) > β + ½` et
l'interpolation bilinéaire (b, si un coin est actif ; la borne par les coins,
§2, sinon) donne `alpha_k(p) ≥ 128` : la couche `k` est opaque en `p` et y
affiche la couleur de `Z`. Pour toute couche `k' < k` : ou bien `k'` est uniforme
d'une zone `Z' ≠ Z` dans `C`, et alors `D_Z'(p) < −β − ½` (puisque `p` est à
plus de `β + ½` pixels de toute frontière), donc par la même borne
`alpha_k'(p) < 125`, la couche est transparente ; ou bien `k'` est uniforme de
`Z` et elle affiche la bonne couleur ; ou bien `k'` n'est pas uniforme et (d)
garantit qu'elle est transparente dans `C`. Le pixel est donc affiché avec la
couleur de `Z` dès la première couche non transparente, et les couches
suivantes sont masquées. Si `k = N − 1`, la dernière couche est uniforme de
`Z` dans `C` (et `Z ∈ S(C)` par (c)) : elle est opaque en `p` et y affiche la
couleur de `Z`, les couches avant étant transparentes ou de couleur `Z` comme
ci-dessus. ∎

**Portée réelle.** La garantie est « identique à la source hors de la bande
d'antialiasing, à ± ½ pixel sur les frontières », comme dans la ROADMAP. La
largeur de la bande dépend du shader : `β + ½` pixels de chaque côté de la
frontière. Le vérificateur mesure la condition (b) (diagnostic « forme ») et
le solveur garantit (a), (c) et (d) ; tant que (b) n'est pas vérifiée par le
solveur, la garantie suppose R1 suffisante pour (b), ce que la campagne G5
mesure.

---

## 5. Le contrat (R1, R2)

Le contrat porte sur l'image **après découpage en zones** (B1 et B2). Il porte
sur la géométrie des zones, indépendamment de toute affectation.

### R1 — Taille des détails

**Définition (continue).** La zone `Z` respecte R1 pour le diamètre `d` si elle
est inchangée par une ouverture morphologique par un disque de diamètre `d` :
`Z = dilate(erode(Z, d), d)`. Une ouverture est anti-extensive (`open(Z) ⊆ Z`) :
il suffit de vérifier que `open(Z) ⊇ Z`. C'est la définition de référence ; le
vérificateur évalue l'approximation discrète ci-dessous.

**Définition discrète (implémentée).** Une ouverture exacte sur l'union des
carrés des pixels n'a pas de calcul linéaire simple ; le vérificateur
l'évalue sur un **réseau à quart de pixel** (4 × 4 points par pixel, dont le
centre), avec la tolérance `ε = √2 / 8 ≈ 0,18` (la demi-diagonale d'une maille
du réseau). Pour un rayon `r = d / 2` :

- la zone est l'union des carrés fermés de ses pixels ; hors de l'image, les
  pixels virtuels portent la zone du pixel de bord le plus proche (les zones
  touchant le bord se prolongent, le bord de l'image n'est pas une frontière) ;
- `ρ(p)` est la distance exacte de `p` au carré du plus proche pixel d'une
  autre zone ;
- un point `e` du réseau est **érodé** si `ρ(e) ≥ r − ε` ;
- le pixel de centre `c` est **conservé** s'il existe un point érodé `e` à
  distance `≤ r` de `c` (en pixels). Sinon il est **trop fin**.

Pourquoi cette tolérance : le point érodé le plus proche d'un pixel conservé
par l'ouverture exacte tombe en général entre deux points du réseau, à moins
de `ε` de l'un d'eux ; comme `ρ` est 1-Lipschitz, ce point du réseau a
`ρ ≥ r − ε` et n'est pas plus loin du pixel. Sans tolérance, un bord à 45°
(cas limite de l'ouverture exacte : le point érodé le plus proche est à
`r − 0,1` du pixel, sur la diagonale entre deux points du réseau) serait
déclaré trop fin pour la plupart des `d`. Avec elle, la règle est **légèrement
plus clémente que l'ouverture exacte** (elle peut conserver un pixel que
l'ouverture exacte retire lorsque sa marge exacte est inférieure à `2 ε`,
jamais l'inverse) et reste **stable** sur les cas limites. Elle est
**linéaire** (deux transformées de distance euclidienne exactes, l'une sur le
réseau) et **monotone** en `d` à `2 ε` près.

Cas de référence (testés dans `tests/unit_tests.cpp`) :

| Forme | Résultat |
|---|---|
| bande de `w` pixels | conservée jusqu'à `d = w + 0,25` sur la grille du quart de pixel (point érodé au milieu : `w / 2 ≥ r − ε`) ; une bande de 3 pixels est trop fine pour `d = 4`, une bande de 4 passe ; pour `d = f√2 = 5,66`, une bande de 5 pixels est trop fine, une bande de 6 passe |
| colonne de 1 pixel | trop fine dès `d = 1,5` ; plus grand `d` sûr : 1,25 |
| ligne diagonale de 1 pixel | trop fine dès `d = 2` (largeur continue 0,71) |
| bande diagonale de 3 pixels | trop fine dès `d = 2,5` (largeur continue 2,1) |
| bord à 45° | conservé à tout `d` raisonnable : l'escalier ne crée pas de zone fine, le point du réseau à un quart de pixel à l'intérieur de la diagonale est à 1,41 du centre du pixel et à 1,77 de l'autre zone |
| angle droit vif | perd son pixel de pointe à partir de `d = 4` (pointe à 2,12 du point érodé le plus proche, rayon 2) ; le pixel voisin est conservé ; plus grand `d` sûr : 3,25 |
| pointe du losange `\|x−8\| + \|y−8\| ≤ 7` | les quatre pointes perdent 3 pixels chacune à `d = 4`, les bords sont conservés |

Le `d` qui suffit (`d_min`) est le **plus grand `d` sûr** : les valeurs de la
grille du quart de pixel sont essayées de 0,25 vers le haut et `d_min` est la
dernière avant le premier échec, donc tous les `d ≤ d_min` passent (la règle
n'étant monotone qu'à `2 ε` près, une dichotomie supposant la monotonie pourrait
donner un `d` qui échoue en dessous). Le balayage s'arrête à `2 f√2` : au-delà,
le rapport indique que R1 passe jusqu'à cette limite.

R1 impose à la fois une largeur minimale `d` et des angles arrondis d'un rayon
`≥ d/2`. Il faut `d ≥ f` : une zone plus étroite que `f` a des coins de cellule
à distance `≥ β` de part et d'autre. La valeur prudente publiée est
`d = f√2` : une bande diagonale de largeur `f√2` a ses deux bords qui passent
exactement par deux coins opposés d'une cellule, donc une seule frontière
traverse la cellule du côté de chaque coin.

### R2 — Densité

**Définition.** Toute fenêtre de texel (`2f × 2f` pixels, §1) contient au plus
`K` zones distinctes.

On compte par fenêtre et non par cellule : quatre zones qui se rejoignent en
croix sur un centre de texel occupent chacune une cellule, mais le texel est
actif pour les quatre et (d) impose alors quatre couches. Le plus petit `K` qui
suffit est le maximum, sur toutes les fenêtres, du nombre de zones. La
vérification est linéaire (`4 f²` lectures par texel).

**Lien avec le modèle.** Les zones desservies dans une cellule occupent des
couches deux à deux distinctes (a et e), donc `|S(C)| ≤ N` est nécessaire. Les
zones actives aux coins de `C` imposent de plus les blocs `3 × 3` de (d). Le
contrat publiant `K = N − 1` garde une couche de marge pour les changements de
couche (§6) et pour la dernière couche (c). La campagne G5 mesure ce qu'il en
est sur les cas pièges.

### Réglages qui suffisent

Le vérificateur calcule, pour une image donnée :

- `d_min` : le plus grand diamètre `d` tel que toutes les zones respectent R1 ;
- `K_min` : le plus petit `K` tel que toutes les fenêtres respectent R2 ;
- les réglages qui éviteraient toute correction : `d ≤ d_min`, `K ≥ K_min`,
  `N ≥ K_min` (ou `K_min + 1` avec la marge prudente), et pour un facteur plus
  petit `f' < f` les valeurs `d_min(f')` et `K_min(f')` recalculées.

---

## 6. Changement de couche

Une zone n'a pas de couche fixe : `owner(k, t) = Z` pour la couche `k` peut
n'être vrai que dans une région de l'image. Sur les texels où `Z` change de
couche, elle occupe deux couches à la fois : les cellules d'un côté la desservent
par `k₁`, celles de l'autre par `k₂`, et le texel de partage `t` a
`owner(k₁, t) = owner(k₂, t) = Z`.

Ce changement n'est possible que si `t` est **inactif** pour `Z`. Si `t` était
actif, (d) imposerait aux quatre cellules autour de `t` d'être uniformes de `Z`
dans `k₁` **et** dans `k₂` ; une cellule ne pouvant desservir deux zones dans la
même couche (e), elle devrait alors vider une couche pour `Z` dans tout le
bloc `3 × 3`, ce qui est précisément le coût d'une couche supplémentaire. Le
changement de couche doit donc se faire dans des fenêtres qui ont de la marge :
c'est la raison pour laquelle la valeur sûre de `K` est `N − 1`.

Exemple : le drapeau italien tient dans deux couches sans changement. Une file
de quatre zones (bleu, blanc, rouge, bleu) tient aussi dans deux couches sans
changement : les deux bandes bleues partagent une couche, les texels qui les
séparent étant inactifs pour l'une et l'autre. En revanche trois zones qui se
rejoignent en Y, chacune touchant les deux autres, demandent trois couches : la
troisième zone devrait changer de couche entre deux de ses frontières, et ce
changement n'a pas de fenêtre de marge (mesuré au §11).

---

## 7. Dépendances vis-à-vis de la phase 1

| Notion | Défendue par | État sur cette branche |
|---|---|---|
| Zone | B1 (couleur), B2 (pixels antialiasés rattachés, couverture) | Cluster de pseudo-luminance (`tagCluster`) ; la segmentation est isolée dans une fonction à remplacer |
| Champ `D_Z`, pente, `β` | B3 (distances exactes, pente en paramètre, échantillonnage au centre du texel) | Distances Chamfer 3/4 de l'étape 5 ; `β = 1` pixel par défaut, paramètre du vérificateur et du solveur |
| Bande d'antialiasing | B6 (`fwidth`) | Bande du shader actuel : ± (β + ½) pixels |
| Solution initiale | B5 (affectation aux couches) | Glouton `extractLayers` actuel, projeté sur les cellules |
| Écriture des couches | B3 | Non écrite : le solveur s'arrête à la table des propriétaires |
| Correction (G6) | Zones B1/B2, palette de B1 | Livrée sur la segmentation de remplacement ; à relancer sur les zones B1/B2 (§12) |

Les définitions du modèle ne changent pas avec la phase 1 : elles portent sur
des ensembles de pixels (`S(C)`), des distances (`D_Z`, `β`) et une affectation.
Seuls les fournisseurs de zones, de distances et de solution initiale
changeront.

---

## 8. Le solveur (G4)

Implémenté dans `CDFLibrary/src/CellSolver.{hpp,cpp}` ; tests sur des cas
construits à la main dans `tests/unit_tests.cpp` (section « Guaranteed mode:
cell solver »).

**Géométrie.** `buildCellProblem` construit, à partir d'une carte de zones
(indice par pixel) : les cellules `(ci, cj)`, `0 ≤ ci ≤ w`, `0 ≤ cj ≤ h`, la
cellule `(0, j)` étant la bande de bord gauche et `(ci, 0)` la bande du haut
(les coins sont bornés aux texels existants, comme le fait le décodeur) ; la
cellule `(ci, cj)` couvre les pixels `x ∈ [f·ci − f/2, f·ci + f/2)`, ses coins
sont les texels `(ci − 1..ci, cj − 1..cj)` ; `S(C)` ; le domaine de chaque
texel (zones ayant un pixel dans le carré `3f × 3f` centré sur lui) ; et
l'**activité** de chaque texel pour les zones de son domaine : le centre du
texel est à distance `≤ β` du carré d'un pixel de la zone (coordonnées de
centres de pixels, `β = 1` par défaut, paramètre). Les distances sont
euclidiennes exactes, calculées en brute dans un rayon `3f + 1` pixels (seule
la règle (b) en a besoin, et seulement près de la frontière).

**Variables.** La table `owner(k, t)`, `t` actif pour son propriétaire ou `∅`
(§3), et pour chaque cellule et couche un **état** : non affecté, mixte
(y compris vide), ou uniforme de `Z`. Les cellules hors des composantes en
conflit gardent leur état initial, sauf si la fermeture les atteint (ci-dessous).

**Solution initiale.** En l'absence de B5, la projection initiale est celle du
glouton actuel : `greedyLayerOf` exécute la segmentation et `extractLayers` du
pipeline « best effort » sur les mêmes zones et renvoie `ℓ(Z)` ; puis
`owner(k, t) = Z` pour la zone `Z` de couche `k` ayant le plus de pixels dans la
fenêtre de `t` (à égalité la plus petite), seulement si `t` est actif pour
`Z`. Les cellules dont une règle échoue sur cette table sont **en conflit** ;
elles sont groupées en **composantes** par connexion 8 (deux cellules sont
adjacentes si elles partagent un texel).

**Recherche.** Pour une composante, un parcours en profondeur énumère, cellule
par cellule (ordre raster, état initial d'abord), le produit des choix par
couche : uniforme de l'une des zones offertes, ou mixte. Sont offertes les
zones de `S(C)` puis les zones actives en un coin de `C` (une cellule peut
devoir être uniforme d'une zone absente, transparente pour elle, parce qu'un
voisin le impose), en écartant celles qui échouent à (b) si la règle est
activée. Deux conditions nécessaires sont vérifiées avant toute propagation :
une cellule qui contient plus de `N` zones, ou qui a un coin actif pour plus de
`N` zones, est insoluble par (a) et (d) seules. Poser `U_Z` dans la couche
`k` :

- écrit `owner(k, t) = Z` sur les coins actifs pour `Z` ;
- propage la **fermeture** de (d) : autour d'un texel actif pour `Z` ainsi
  possédé, les quatre cellules sont uniformes de `Z` dans la couche `k` ;
  une cellule hors de la composante devient une variable (**croissance**) et
  les propriétaires que ses couches uniformes initiales réclamaient sont
  relâchés, sauf si une autre cellule uniforme autour du texel les impose
  encore ;
- si un coin inactif pour `Z` est possédé par `Z'` dans cette couche, ce
  propriétaire ne peut rester : les cellules autour uniformes de `Z'` dans
  cette couche sont **relâchées** (elles deviennent des variables, servies
  peut-être dans une autre couche) ; une cellule déjà affectée de la
  composante (ou par la fermeture de ce choix) rend le choix impossible.

Poser « mixte » met les coins à `∅` ; une cellule voisine uniforme, dans cette
couche, d'une zone active en ce coin a besoin du coin et est **relâchée** de la
même façon (variable, ou choix impossible si elle est déjà affectée). Après
chaque choix, toute cellule entièrement affectée dont les règles ont pu changer
(autour des texels modifiés, autour des cellules modifiées, et leurs voisines)
est revérifiée par (a), (b), (c), (d), sauf une cellule hors de la composante
qui violait déjà la règle sur la table de référence : elle appartient à une
autre composante, résolue ensuite à partir de la table produite par celle-ci.
Un choix accepté suivi d'un échec plus bas est annulé avant le choix suivant.
La recherche est donc exacte sur la composante et sa fermeture ; elle est
exponentielle dans le pire cas et bornée par deux limites (nombre de pas, nombre
de cellules ajoutées par croissance ou relâchement, 256 par défaut) : une
composante qui en dépasse une est déclarée **bornée** (non résolue, sans noyau
réduit). Une solution est acceptée seulement si, cellule par cellule, elle
satisfait les règles ; les tests vérifient en plus la table finale sur toutes
les cellules.

**Cas construits** (24 × 24, `f = 4`, sans la règle (b) sauf mention) :

| Cas | Projection initiale | Résultat |
|---|---|---|
| Trois bandes verticales (frontières sur les centres des texels, actifs pour les deux zones qu'ils séparent), `N = 2` | zones 0 et 2 en couche 0 | aucun conflit ; chaque texel frontière appartient à une zone par couche |
| Croix dont le croisement est le centre du texel (2, 2), actif pour les 4 zones | zones 0 et 1 en couche 0 (conflit) | `N = 4` : résolu, le texel central appartient aux 4 zones dans 4 couches distinctes ; `N = 3` : insoluble, noyau irréductible |
| Croix dont le croisement est le centre de la cellule (texel (2, 2) partagé par les 4 zones) | une zone par couche | `N = 4` : aucun conflit ; `N = 3` : insoluble |
| Jonction en Y : deux zones au-dessus, tige de 4 pixels (zone 2) ; les cellules de la tige sont prises entre un texel actif pour {0, 2} et un texel actif pour {1, 2} | zones 0 et 1 en couche 0 (conflit) | `N = 3` : résolu ; `N = 2` : insoluble (trois couches distinctes imposées) |
| Croix avec la règle (b), `N = 4` | une zone par couche | insoluble : les 4 cellules du croisement échouent à (b) (angle droit vif, cf. R1) |
| Roue (64 × 64) : moyeu `r < 6`, `S` secteurs `6 ≤ r < 20`, fond ; le moyeu et deux secteurs se rencontrent dans des cellules de trois zones le long de chaque rayon | zone `q` en couche `q % N` | `S = 4` : `N = 3` résolu (les secteurs alternent entre deux couches, moyeu et fond prennent la troisième) ; `S = 3` et `S = 5` : `N = 3` insoluble (cycle impair de secteurs deux à deux adjacents autour du moyeu, §11.1), noyau irréductible dont l'aire de conflit fait le tour du moyeu, `N = 4` résolu |

**Sur une image réelle.** `patrick_star_512.png` avec la segmentation de
remplacement (§9, 13 556 zones) : 2 608 cellules en conflit en 12 composantes,
`N = 3` : 11 composantes insolubles et 1 bornée, 1,1 s ; `N = 4` : 10
insolubles et 1 bornée, 1,3 s. Les composantes insolubles viennent de la
segmentation de remplacement (bandes d'un pixel de large autour de chaque
contour, plus de `N` zones dans une cellule) ; la mesure sera refaite avec les
zones B1/B2.

**Noyau et aire de conflit.** Si une composante n'a pas de solution, le solveur
renvoie deux ensembles de cellules. Le **noyau** est un ensemble de cellules
dont les contraintes, à elles seules, sont contradictoires : la recherche échoue
sur ce sous-ensemble même quand toutes les autres cellules restent libres
(hors composante, elles gardent leur état initial, mais la fermeture peut les
faire croître comme pour toute solution). Fixer les autres cellules en conflit
à leur état initial, qui viole les règles, ne prouverait rien : c'est pourquoi
la réduction teste le sous-ensemble seul. Elle retire les cellules une à une et
recherche à nouveau : une cellule retirée qui laisse encore le sous-ensemble
insoluble est ôtée du noyau ; le noyau est **irréductible** (retirer une
cellule de plus le rend satisfaisable), pas minimal en nombre de cellules, et
se réduit souvent à une seule cellule dont chaque affectation se propage
jusqu'à la contradiction (cycle impair du §11.1). Le rapport donne donc aussi
l'**aire de conflit** : toutes les cellules (de la composante ou ajoutées par
croissance) que la recherche exhaustive avait touchées au moment de son
impasse la plus profonde ; c'est elle qui localise le défaut pour la
correction (G6). La réduction n'est tentée que pour les composantes d'au plus
32 cellules (`maxKernelCells`) ; sinon le noyau est la composante entière et
le rapport l'indique (`irreducible = false`).

**Sortie.** La table `owner(k, t)` et un rapport (`CellSolverReport`) :
cellules, cellules en conflit par règle, composantes, composantes résolues,
insolubles ou bornées, noyaux, pas de recherche. L'écriture des textures (par
couche, en ne regardant que les zones des texels propriétaires) utilisera le
calcul de distance de B3 et n'est pas faite par le solveur.

---

## 9. Le vérificateur (G3)

`cdf_verify` (outils/`cdf_verify.cpp`, bibliothèque `CDFLibrary/src/Verify.cpp`)
lit une image TGA, `f`, `N`, `d` et `K`, segmente l'image en zones, puis
produit :

- un **rapport** texte : nombre de zones ; pour R1 le nombre de pixels trop
  fins, les zones concernées et les zones qui disparaissent entièrement ; pour
  R2 le nombre de fenêtres trop denses et le plus grand nombre de zones dans
  une fenêtre ; les **réglages qui suffisent** : `d ≤ d_min` (plus grand `d`
  sûr, §5), `K ≥ K_min`, `N ≥ K_min`, et pour des facteurs plus petits
  `f' < f` les valeurs `K_min(f')` et la vérification de R1 à `d = f'√2` ;
- une **carte des violations** (`--map`, TGA) : image source assombrie à 35 %,
  pixels trop fins (R1) en rouge, fenêtres trop denses (R2) encadrées en cyan ;
- avec `--list-zones`, la liste des zones concernées (taille, boîte englobante,
  pixels trop fins, fenêtres denses) ; avec `--strict`, un code de retour non
  nul quand le contrat est violé.

Il est linéaire en le nombre de pixels (à `d` donné : deux transformées de
distance, l'une sur le réseau à quart de pixel, soit `16 wh` points ; le
balayage de `d_min` ajoute au plus `8 f√2` passes, arrêtées à `2 f√2` ; `4 f²`
lectures par texel pour R2) : 2,4 s pour `patrick_star_512.png` (f = 4),
moins de 2 s pour les images 256×256 du corpus, machine de développement.

**Segmentation des zones.** Tant que la phase 1 n'est pas fusionnée,
`segmentZones()` appelle la segmentation actuelle de l'encodeur
(`computePseudoLuminosity` puis `tagCluster` sur la pseudo-luminosité). Cette
segmentation crée une micro-zone par pixel antialiasé et découpe le fond en
plusieurs grappes ; **ces zones ne sont pas celles sur lesquelles le contrat
est défini** et les rapports ci-dessous sont donc surtout une mesure de cette
placeholder, à reprendre avec les zones B1/B2 (le code est isolé dans
`segmentZones`, avec un commentaire, pour ce remplacement).

### Rapports du corpus (f = 4, N = 3, d = f√2 = 5,66, K = N − 1 = 2)

| Image | Zones | Pixels trop fins | Zones qui disparaissent | `d_min` | Fenêtres trop denses | Zones max / fenêtre | `K_min` | Contrat |
|---|---|---|---|---|---|---|---|---|
| `disk` | 2 | 0 (0 %) | 0 | 6,25 | 0 (0 %) | 2 | 2 | respecté |
| `flag` | 3 | 0 (0 %) | 0 | ≥ 11,31 (limite) | 0 (0 %) | 2 | 2 | respecté |
| `checker8` | 1024 | 3844 (5,9 %) | 0 | 3,25 | 3844 (93,8 %) | 4 | 4 | violé |
| `cross_cell` | 4 | 4 (0,006 %) | 0 | 3,25 | 4 (0,1 %) | 4 | 4 | violé |
| `cross_texel` | 4 | 4 (0,006 %) | 0 | 3,25 | 1 (0,02 %) | 4 | 4 | violé |
| `rings` | 31 | 28 (0,04 %) | 4 | 3,25 | 0 (0 %) | 2 | 2 | violé |
| `wheel5` | 2 | 80 (0,12 %) | 0 | 1,25 | 0 (0 %) | 2 | 2 | violé |
| `lines_h` | 9 | 2560 (3,9 %) | 4 | 1,25 | 324 (7,9 %) | 3 | 3 | violé |
| `lines_diag` | 1068 | 10237 (15,6 %) | 1035 | 1,25 | 2791 (68,1 %) | 10 | 10 | violé |
| `noise` | 15826 | 16384 (100 %) | 15826 | 1,25 | 1024 (100 %) | 64 | 64 | violé |
| `patrick_star_512` | 13556 | 27202 (10,4 %) | 13533 | 1,25 | 3590 (21,9 %) | 53 | 53 | violé |

Lecture :

- les deux cas qui respectent le contrat sont les seuls dont les zones sont
  larges et peu nombreuses ;
- `checker8` ne perd que les **pointes des angles droits** de ses carrés
  (§5) : 3844 pixels, `d ≤ 3,25` lui suffit pour R1, mais il lui faut
  `K = 4` (le croisement de quatre carrés sur un centre de texel), le piège
  annoncé en R2 ; les deux croix échouent pour la même raison (`K = 4`, une
  fenêtre) ;
- `lines_h` contient des traits de 1 à 4 pixels : à `d = 2` les traits de
  1 pixel sont déclarés trop fins (256 pixels), à `d = 3` ceux de 1 et 2
  pixels (768), à `d = 4` ceux de 1 à 3 pixels (1536), à `d = 4,5` les quatre
  largeurs (2560, les quatre zones disparaissent) : exactement le modèle du
  §5 (une bande de `w` pixels passe jusqu'à `w + 0,25`) ;
- les cas à zones microscopiques (`noise`, `patrick`, `lines_diag`) mesurent
  surtout la segmentation placeholder : `K_min = 53` pour Patrick n'a de sens
  qu'avec les zones B1/B2.

## 10. État de l'implémentation

À tenir à jour avec les commits de la phase 2.

| Point | État |
|---|---|
| G1 Modèle | Ce document |
| G3 Vérificateur | Livré : `CDFLibrary/src/Verify.cpp`, `tools/cdf_verify.cpp`, tests dans `tests/unit_tests.cpp` et `ctest` (`cdf_verify_patrick`), rapport du corpus au §9. Segmentation des zones : placeholder (§9) |
| G4 Solveur | Livré : `CDFLibrary/src/CellSolver.{hpp,cpp}`, tests sur cas construits dans `tests/unit_tests.cpp` (bandes, croix, jonction en Y, roues), modèle et mesures au §8. Recherche exhaustive par composante, noyau irréductible et aire de conflit. Écriture des textures non faite (B3). Projection initiale : glouton actuel (B5 à venir) |
| G5 Mesures | Livré : §11. `N_min = K_min` sur les cas pièges de base, mais `N_min = K_min + 1` sur le contre-exemple de la ROADMAP (roue à nombre impair de secteurs) : la marge `K = N − 1` est justifiée ; (b) à 0,5 px plus stricte que R1 sur les coins arrondis ; contrat publié inchangé (`K = N − 1`, `d = f√2`) |
| G6 Correction | Livrée : `CDFLibrary/src/Correction.{hpp,cpp}`, option `--correct` de `cdf_verify`, tests `testCorrectionThinLine` et `testCorrectionSolverAndDensity`. Mesurée seulement sur la segmentation de remplacement (§12) : sans objet tant que les zones B1/B2 ne sont pas là |
| G7 Écriture | Non faite : dépend de B3 (pente exacte) |

---

## 11. Campagne de mesures G5 : `K`, `d` et la règle (b)

Mesures faites avec le solveur (§8) et le vérificateur (§9) sur des cartes de
zones synthétiques construites directement (pas de segmentation), `f = 4`,
règle (b) désactivée sauf mention, projection initiale « zone `z` dans la
couche `z mod N` ». `K_min` est le plus grand nombre de zones dans une fenêtre
de texel (`2f × 2f` pixels centrée sur le texel) ; `N_min` est le plus petit
`N` pour lequel le solveur ne trouve aucune cellule en conflit ou résout toutes
les composantes.

### 11.1. `K` contre `N`

| Cas (40 × 40) | `K_min` | `N_min` | Pas à `N_min − 1` | Pas à `N_min` |
|---|---|---|---|---|
| Trois bandes, frontières sur les centres des texels | 2 | 2 | 24 | 0 |
| Croix sur le centre d'un texel (texel actif pour les 4 zones) | 4 | 4 | 29 | 0 |
| Croix sur le centre d'une cellule | 4 | 4 | 1 | 0 |
| Jonction en Y, tige de 4 px | 3 | 3 | 7 | 0 |
| Secteurs : 5 autour d'un texel | 5 | 5 | 1 279 | 0 |
| Secteurs : 6 autour d'un texel | 6 | 6 | 21 044 | 0 |
| Damier 4 px, 4 zones | 4 | 4 | 1 | 0 |
| Damier 4 px, 2 zones | 2 | 2 | 1 | 0 |
| Anneaux concentriques de 4 px, 2 zones | 2 | 2 | 1 | 0 |

Sur ces cas, `N_min = K_min` : le solveur n'a pas besoin de marge, et à
`N = K_min` la projection une-zone-par-couche est déjà une solution. Avec la
règle (b), aucun `N` ne suffit pour la croix (les quatre cellules du
croisement échouent à (b), §8).

**Le contre-exemple de la ROADMAP : la roue.** Une roue (64 × 64, `f = 4`) :
moyeu de rayon 6 (zone 0), `S` secteurs entre les rayons 6 et 20 (zones 1 à
`S`), fond (zone `S + 1`). Toute fenêtre de texels voit au plus trois zones
(`K_min = 3` pour `S ≤ 5`, 4 pour `S ≥ 6` où le moyeu est adjacent à trois
secteurs étroits dans une même fenêtre). Mais les secteurs sont deux à deux
adjacents autour du moyeu : le long de chaque rayon, les cellules où le moyeu
rencontre deux secteurs contiennent trois zones, qui occupent trois couches
deux à deux distinctes. Les secteurs forment donc un cycle à colorier avec
deux couches (la troisième étant prise par le moyeu, qui touche tous les
secteurs) :

| `S` | `K_min` | `N = 2` | `N = 3` | `N = 4` |
|---|---|---|---|---|
| 3 | 3 | insoluble | **insoluble** (recherche exhaustive, 3 350 pas ; noyau d'une cellule, aire de conflit de 283 cellules autour du moyeu) | résolu |
| 4 | 3 | insoluble | résolu (294 pas : secteurs 1 et 3 en couche 1, secteurs 2 et 4 en couche 0, moyeu et fond en couche 2) | résolu |
| 5 | 3 | insoluble | **insoluble** (8 768 pas ; aire de conflit de 275 cellules) | résolu |
| 6 | 4 | insoluble | insoluble (`K_min = 4`) | résolu |
| 7 | 4 | insoluble | insoluble (`K_min = 4`) | résolu |

Un nombre **impair** de secteurs ne se colorie pas avec deux couches : il faut
`N = 4 = K_min + 1`, bien qu'aucune fenêtre ne voie plus de trois zones. C'est
exactement le contre-exemple cité par la ROADMAP pour `K = N − 1`, et la
mesure le **confirme** : la marge d'une couche est nécessaire pour les
changements de couche autour d'une zone entourée d'un cycle impair de voisines
(§6). Le contrat `K = N − 1` est donc **conservé**, et ces cas justifient en
outre qu'on ne le relâche pas ; les mesurer exige une limite de croissance
plus grande que la valeur par défaut (256 cellules), l'aire du cycle dépassant
250 cellules.

Sur le corpus synthétique (zones de remplacement, `N = 3`, sans la règle (b)) :
`disk`, `flag`, `wheel5`, `lines_h` n'ont aucune cellule en conflit (`K_min =
2`) ; `checker8` (`K_min = 4`) a 961 composantes d'une cellule, toutes
insolubles (quatre zones dans une cellule, 1,7 s) ; `cross_texel` et
`cross_cell` (`K_min = 4`) sont insolubles à `N = 3` (texel actif pour quatre
zones, cellule de quatre zones) ; `rings` (anneaux de 4 px, trop fins pour R1
à `d = f√2`) a 4 composantes insolubles par (c) ; `lines_diag` (lignes
diagonales d'un pixel) a 19 composantes insolubles (zones trop fines : plus de
`N` zones dans une cellule) ; `noise` a toutes ses cellules en conflit,
insolubles pour la même raison. Sur `patrick_star_512.png` (zones de
remplacement) : `N = 3`, 2 608 cellules en conflit en 12 composantes, 11
insolubles et 1 bornée ; `N = 4`, 10 insolubles et 1 bornée (bandes d'un pixel
de la segmentation de remplacement). Ces chiffres seront à reprendre avec les
zones B1/B2.

### 11.2. `d`, la règle (b) et les coins

Erreur maximale `|bilin(D_Z aux coins) − D_Z|` sur les pixels de la bande
(`|D_Z| ≤ β + ½`), par couple (cellule, zone) à coin actif, pour une zone
carrée dont un coin convexe est arrondi par un quart de cercle de rayon `r`
(80 × 80) ; tolérance de (b) : 0,5 px.

| Forme | Erreur maximale | (b) à 0,5 px | `d_min` du vérificateur (R1) |
|---|---|---|---|
| Droite axiale | 0 | passe | ≥ 6,25 |
| Droite à 45° (cellules intérieures) | ≤ 0,5 | passe | ≥ 6,25 |
| Coin droit vif (`r = 0`) | 1,05 px | échoue | 3,25 |
| `r = 2` | 0,87 px | échoue | 6,25 |
| `r = 4` | 0,55 px | échoue | 6,25 |
| `r = 6` | 0,68 px | échoue | 6,25 |
| `r = 8` | 0,53 px | échoue | 6,25 |
| `r = 10` | 0,45 px | passe | 6,25 |
| `r = 12` | 0,71 px | échoue | 6,25 |
| `r = 16` | 0,44 px | passe | 6,25 |
| Disque de rayon 16 | 0,63 px | 24 échecs | 6,25 |
| Disque de rayon 4 | 1,57 px | 15 échecs | 6,25 |
| Anneaux de 4 px | 1,92 px | tous échouent | trop fins |

R1 à `d = f√2 = 5,66` accepte tout coin arrondi de rayon `≥ 2` px et rejette le
coin vif ; la règle (b) à 0,5 px est **plus stricte** : elle ne passe de façon
sûre qu'à partir de `r ≈ 10`, et entre 4 et 12 le résultat dépend de
l'alignement de l'escalier de pixels sur la grille des texels (0,45 à 0,71 px).
La tolérance de 0,5 px est donc à la limite de ce que l'interpolation bilinéaire
d'un champ escalier peut donner sur une frontière courbe ; à 0,75 px, `r ≥ 4`
passe et le coin vif échoue encore (1,05 px).

**Décision.** Le contrat publié reste `K = N − 1`, `d = f·√2`, tolérance (b)
0,5 px : les mesures ne montrent pas qu'une valeur plus grande est sûre (un
coin vif reste à 1,05 px) ni qu'une plus petite est nécessaire (les droites
sont exactes). Une zone qui échoue à (b) est signalée par le noyau et corrigée
comme une violation de R1. Le recalage définitif de la tolérance (et donc du
lien entre `d` et le rayon minimal des coins, `r ≈ 2d/f` à 0,5 px) dépend de
B3 (pente exacte du champ, donc largeur de bande) et sera refait avec les
zones B1/B2 : avec la segmentation de remplacement, `patrick_star_512.png` a
`K_min = 53` et 13 556 zones, ce qui ne mesure que le placeholder.


---

## 12. Correction des zones (G6)

### 12.1. Principe

Le contrat ne dit pas « refuser une image », il dit *ne jamais être silencieux* :
une image qui ne respecte pas le contrat doit être **corrigée** de façon
explicite, et la correction doit être **rapportée**. La correction agit sur la
carte des zones (un identifiant de zone par pixel) avant l'encodage ; elle ne
touche pas à la couleur des pixels. Chaque modification est un événement
`CorrectionEvent` (rognage, épaississement ou fusion, règle qui l'a provoquée,
zones concernées, nombre de pixels, boîte englobante) et l'outil imprime le
rapport.

| Violation | Correction |
|---|---|
| R1 : une zone a des pixels trop fins pour `d`, mais le reste de la zone survit à l'ouverture | **Rogner** (`Trim`) : ses pixels trop fins sont donnés aux zones adjacentes. C'est l'ouverture morphologique elle-même, l'opération de référence de R1 : un angle vif devient un coin arrondi de rayon `d/2`, un bras plus fin que `d` disparaît |
| R1 : la zone entière est trop fine (trait, point) : l'ouverture la vide | **Épaissir** (dilater ses pixels de `d/2`) ou, selon la politique, **la supprimer** (fusion dans le voisin de couleur la plus proche) |
| R2 : plus de `K` zones dans une fenêtre de texel | **Fusionner** dans la fenêtre la zone la moins importante |
| Noyau de conflit insoluble dans la couche (solveur, §8) | **Fusionner** dans l'aire de conflit la zone la moins importante |

Pourquoi rogner et non épaisser une zone qui survit à l'ouverture : une
dilation ne peut pas arrondir un coin, elle ne fait que l'agrandir ; le pixel
de pointe reste trop fin, et si l'on répète l'épaississement la zone grossit
jusqu'à manger toute la bande (mesuré : 9 tours, 18 épaississements, une zone
finissant par disparaître sur un carré de 10 × 10 muni d'un bras). L'ouverture,
elle, est idempotente : rognée une fois, la zone respecte R1 (au ε de tolérance
près ; un second rognage est prévu, puis la zone est traitée comme un détail).

Les fusions sont régies par la même règle : *importance* d'une zone = aire ×
(1 + contraste moyen avec les voisins / 255). La couleur cible est le voisin de
couleur moyenne la plus proche parmi les zones de la fenêtre (R2) ou de l'aire
de conflit (solveur). La couleur moyenne d'une zone est fixée au départ et ne
bouge pas quand la zone grossit ou maigrit.

### 12.2. Boucle de correction

`correctZones` répète jusqu'à stabilisation ou `maxRounds` (32 par défaut) :

1. **R1** : les pixels plus fins que `d` sont marqués (ouverture discrète du §5
   sur chaque zone, rayon `d/2`, mêmes opérations que le vérificateur). Pour
   chaque zone marquée :
   - si seuls certains pixels sont trop fins : **rognage**. Chaque pixel trop fin
     est donné à la zone adjacente qui en tient le plus de voisins 4-connexes
     (pour ne pas créer de pointe d'un pixel chez le destinataire), la plus
     proche en luminance en cas d'égalité. Un pixel rendu trop fin *par* un
     voisin plus fin que sa propre zone (les deux pixels de part et d'autre de
     la racine d'un trait d'un pixel) attend que cette zone soit rognée : la
     zone qui a le plus de pixels trop fins passe d'abord ;
   - si la zone entière est trop fine (tout disparaît à l'ouverture) : c'est un
     **détail**. En politique `auto`, il est épaissé si la zone est grande
     (aire ≥ `deleteAreaThreshold`, 64 px : un objet ne doit pas disparaître
     pour un bras trop fin) ou si c'est un détail allongé et contrasté (aire <
     64, allongement ≥ 3, contraste ≥ 48 : un trait) ; sinon il est supprimé
     (fusion dans le voisin de couleur la plus proche). En politique `thicken`
     il est toujours épaissé, en politique `delete` toujours supprimé ;
   - l'épaississement ajoute à la zone les pixels situés à `⌊d/2⌋ + 1` pixels
     ou moins de ses pixels trop fins, puis rend **une fois** à leur zone
     d'origine les pixels ajoutés qui seraient encore trop fins (l'ouverture de
     la dilation). On n'itère pas : rendre un pixel réduit le champ de
     distance des pixels derrière lui, et l'itération mangerait toute la bande.
     Après deux épaississements consécutifs sans gain, la zone est supprimée.
     Les dilations d'un tour sont calculées une par zone sur leur boîte
     englobante, puis un seul marquage global rend les pixels encore trop fins.
2. **R2** : pour chaque fenêtre en violation, on fusionne dans la fenêtre la
   zone de plus faible importance ; on recompte.
3. **Solveur** (si `correctSolverFailures`, par défaut) : projection initiale
   `q % N` sur les cellules, puis pour chaque noyau insoluble, fusion de la
   zone la moins importante de son aire de conflit. Le solveur est relancé
   tant qu'il reste des composantes insolubles et que le nombre de zones
   vivantes diminue.
4. Les zones vidangées (aire nulle) sont retirées ; la couleur cible d'une
   zone supprimée est son voisin de couleur la plus proche (ou la zone 0 si
   elle n'a aucun voisin).

Chaque tour est linéaire dans le nombre de pixels et de fenêtres plus le coût
du solveur ; le nombre de tours est borné par `maxRounds` et par le nombre de
zones (un tour sans rognage, ni fusion, ni épaississement est le dernier).

### 12.3. Ce que la correction ne fait pas

- **Elle ne déplace pas la jonction** de deux zones pour résoudre une
  violation de (b) : l'alternative « déplacer la jonction », évoquée dans la
  ROADMAP pour les coins, n'est pas implémentée ; un coin qui échoue à (b)
  est signalé par le noyau du solveur et traité comme les autres conflits de
  couche (fusion), ce qui est plus destructif que nécessaire. À reprendre avec
  B3 (pente exacte) quand la largeur de bande sera connue.
- **Pas de masque de priorité** : aucune zone n'est protégée ; l'importance
  (aire × contraste) fait office de priorité implicite.
- **Pas de réduction de palette** : les couleurs ne sont pas quantifiées, les
  fusions se font entre couleurs existantes. La réduction de palette (étape 1
  de la ROADMAP) est du ressort de B1.
- **L'image corrigée n'est pas encodée** : `--correct` écrit une image TGA où
  chaque pixel garde sa couleur, sauf ceux qui ont changé de zone alors que
  leur zone d'origine existe encore (pixels ajoutés par un épaississement,
  pixels rognés) : ils prennent la couleur moyenne d'origine de leur nouvelle
  zone. L'encodage proprement dit (G7) dépend de B3.

### 12.4. Résultats

`tests/unit_tests.cpp` :

- `testCorrectionThinLine` : trait d'un pixel de large, `d = 5,66` → épaissé
  (R1 respecté, au moins un événement « thicken ») ; en politique `delete`, il
  est fusionné dans la zone 0 (18 pixels) ; en politique `auto`, le trait (18
  pixels, allongement 18, contraste 50) est épaissé et un carré de 3 × 3 de la
  même couleur (9 pixels, allongement 1) est supprimé. Un carré de 10 × 10
  muni d'un bras d'un pixel (survit à l'ouverture) est rogné en un tour :
  quatre coins et bras donnés au fond, corps intact, R1 respecté, aucune
  fusion, aucun épaississement.
- `testCorrectionSolverAndDensity` : roue à 3 secteurs à `N = 3` (insoluble)
  → 1 à 2 fusions, solveur résolu après correction ; croix sur un centre de
  texel avec `K = 2` → R2 respecté, au moins 2 fusions, au plus 2 zones
  vivantes ; composante limitée (`maxGrownCells = 256`) : l'aire de conflit
  rapportée n'est pas vide.

`cdf_verify docs/patrick_star_512.png --d 5.66 --correct patrick_corrected.tga
--max-rounds 32` : **2 tours, 13 410 fusions, 248 épaississements, 25
rognages, 4 zones vivantes à la fin**, en une dizaine de secondes. Ce résultat
est sans objet : avec la segmentation de remplacement, `patrick_star_512.png`
produit 13 556 micro-zones de pseudo-luminance, et une fusion qui respecte
`K = 2` n'a d'autre issue que de tout absorber. La correction ne sera mesurée
utilement qu'avec les zones B1/B2 ; son code et ses tests sont prêts.

### 12.5. Utilisation

```
cdf_verify image.tga|image.png|image.png --factor 4 --layers 3 --d 5.66 --K 2 --correct out.tga
                   [--thin-policy auto|thicken|delete] [--max-rounds N]
                   [--max-events M]
```

Le rapport (nombre de tours, fusions, épaississements, rognages, R1/R2
respectés, état du solveur, pixels fins restants, zones vivantes) est imprimé
à la fin du rapport de vérification.
