# Mode garanti : modèle formel, contrat, vérificateur et solveur

Ce document décrit le **mode garanti** de la ROADMAP (phase 2, points G1 à G5) tel
qu'il est modélisé et implémenté sur la branche `vibe/phase2`. Il complète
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
propriétaires non vides de ses coins. La couche `k` est, dans `C` :

- **uniforme** de zone `Z` si `O(C, k) = {Z}` et si les quatre coins ont
  `owner = Z` (aucun `∅`) ;
- **vide** si les quatre coins ont `owner = ∅` ;
- **mixte** dans tous les autres cas (deux propriétaires distincts, ou un
  propriétaire et un `∅`).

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

**(b) Forme.** La couche `k` est uniforme de `Z` dans `C` et au moins un coin est
actif pour `Z` : l'interpolation bilinéaire de `D_Z` à partir des quatre coins
doit approcher `D_Z` lui-même. Précisément, pour tout pixel `p` de `C` :

> `| bilin(D_Z aux quatre coins de C, p) − D_Z(p) | ≤ ½ pixel.`

C'est la traduction exacte de « un seul bord, à peu près droit » : la condition
porte sur le champ, pas sur la géométrie, et elle est vérifiable numériquement
pour chaque couple (cellule, zone). Elle ne dépend pas de l'affectation des
couches, seulement de la forme de `Z` autour de `C`. Si aucun coin n'est actif,
la condition est vide (couche transparente dans `C`, §2).

**(c) Couverture.** La dernière couche est toujours visible là où aucune couche
avant n'est opaque. Dans `C`, soit elle desservie une zone présente à l'avant :

> `la dernière couche est uniforme dans C d'une zone de S(C)`,
> `ou bien toute zone de S(C) est desservie à l'avant par une couche k < N − 1`.

Dans le second cas, les pixels de `C` hors bande sont tous couverts par la
couche de leur propre zone ; la dernière couche n'y apparaît pas. Une dernière
couche mixte ou uniforme d'une zone absente de `C` est permise **seulement** dans
ce second cas : sa couleur n'apparaît alors que dans la bande.

**(d) Transparence des couches mixtes.** Pour toute couche `k < N − 1` non
uniforme dans `C` (mixte ou vide de propriétaire mais avec un coin actif) :

> `tout coin t de C tel que owner(k, t) = Z est inactif pour Z : D_Z(t) < −β.`

Un coin `∅` est inactif par construction (`alpha = 0`). La condition (d)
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
il suffit de vérifier que `open(Z) ⊇ Z`.

**Définition discrète.** On travaille sur les centres de pixels. Pour un rayon
`r = d/2` :

- `Z` est **érodée** en `p ∈ Z` si tout pixel `q` à distance (euclidienne, entre
  centres) `≤ r` de `p` appartient à `Z`, c'est-à-dire si la distance de `p` au
  complément de `Z` est `> r` ;
- `p ∈ open_r(Z)` s'il existe un pixel érodé `e` à distance `≤ r` de `p`.

Le bord de l'image n'est pas une frontière : la zone se prolonge hors de
l'image (les zones qui touchent le bord ne sont pas érodées par lui). La
largeur minimale d'une bande de `w` pixels qui respecte R1 est `w ≥ d` : une
bande de 3 pixels est supprimée pour `d = 4`, une bande de 4 pixels est
conservée. Les pixels de `Z \ open(Z)` sont les pixels **trop fins**.

La vérification est linéaire : une transformée de distance euclidienne exacte
(Felzenszwalb et Huttenlocher, séparable) pour l'érosion, une seconde sur
l'ensemble érodé pour la dilatation. Le plus grand `d` qui respecte R1 pour
toutes les zones (le `d` qui suffit) s'obtient par dichotomie sur `d`, en
six passes environ (`d` par pas de ½ pixel).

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

Les définitions du modèle ne changent pas avec la phase 1 : elles portent sur
des ensembles de pixels (`S(C)`), des distances (`D_Z`, `β`) et une affectation.
Seuls les fournisseurs de zones, de distances et de solution initiale
changeront.

---

## 8. Le solveur (G4)

**Variables.** `owner(k, t)` pour chaque texel `t` et chaque couche `k < N`.
Le domaine de `t` est `{∅} ∪ {Z : Z a un pixel dans le carré de `3f × 3f`
pixels centré sur `t`}` : une zone plus loin ne peut être ni présente dans les
cellules de `t`, ni active en un coin de ces cellules.

**Contraintes.** (a), (c) et (d) pour chaque cellule ; (b) est une propriété
géométrique précalculée par couple (cellule, zone), que le solveur peut
interdire comme cellule uniforme.

**Solution initiale.** Le glouton `extractLayers` affecte une couche `ℓ(Z)` à
chaque zone. On projette : `owner(k, t) = Z` pour la zone `Z` de couche `ℓ(Z) = k`
qui a le plus de pixels dans la fenêtre de `t` (à égalité, la plus proche du
centre de `t`). Les cellules dont une contrainte échoue sont **en conflit**.

**Recherche.** Les cellules en conflit sont groupées en **composantes** par
adjacence (deux cellules sont adjacentes si elles partagent un texel, donc
voisines à huit). Pour une composante, les variables sont les texels de ses
cellules ; les contraintes sont ses cellules et leurs voisines (qui partagent
des texels avec elles). Les autres texels gardent la valeur initiale. Une
recherche avec retour arrière parcourt les variables cellule par cellule,
valeur initiale d'abord, et propage la fermeture `3 × 3` de (d) : poser
`owner(k, t) = Z` avec `t` actif pour `Z` fixe les huit voisins de `t` à `Z`
dans la couche `k`. Chaque cellule complète est vérifiée par (a), (c) et (d).

**Noyau de conflit.** Si une composante n'a pas de solution, le solveur
renvoie son **noyau** : un ensemble de cellules dont les contraintes, à elles
seules, sont contradictoires. Il est obtenu en retirant les cellules une à une
et en résolvant à nouveau : une cellule retirée qui laisse le problème
insatisfaisable est ôtée du noyau. Le noyau est **irréductible** (retirer une
cellule de plus le rend satisfaisable), pas minimal en nombre de cellules.
Pour les grandes composantes, la réduction est bornée et le noyau renvoyé est
la composante entière, ce que le rapport indique.

Le noyau sert à la correction (G6) : les zones des cellules du noyau sont
celles qu'il faut fusionner ou épaissir.

**Sortie.** La table `owner(k, t)` et un rapport : cellules en conflit,
composantes, solutions trouvées, noyaux. L'écriture des textures (par couche,
en ne regardant que les zones des texels propriétaires) utilisera le calcul de
distance de B3 et n'est pas faite par le solveur.

---

## 9. Le vérificateur (G3)

`cdf_verify` lit une image TGA, `f`, `N`, `d` et `K`, segmente l'image en zones,
puis produit :

- une **carte des violations** (TGA) : image source assombrie, pixels trop fins
  (R1) en rouge, fenêtres trop denses (R2) encadrées en cyan avec leur nombre
  de zones ;
- un **rapport** : nombre de zones, de pixels trop fins par zone, fenêtres trop
  denses et zones concernées, `d_min` et `K_min`, réglages qui suffisent
  (`N`, `d`, et pour `f' < f`) ;
- en option, le **diagnostic de forme** (b) : pour chaque cellule et zone
  présente, l'écart maximal entre l'interpolation bilinéaire du champ aux coins
  et le champ exact ; les cellules où il dépasse ½ pixel sont signalées.

Il est linéaire en le nombre de pixels (à constantes près : dichotomie sur `d`,
`4 f²` lectures par texel pour R2) et sert aussi d'outil indépendant, avant
tout encodage.

---

## 10. État de l'implémentation

À tenir à jour avec les commits de la phase 2.

| Point | État |
|---|---|
| G1 Modèle | Ce document |
| G3 Vérificateur | `CDFLibrary/src/Verify.cpp`, `tools/cdf_verify.cpp` |
| G4 Solveur | `CDFLibrary/src/CellSolver.cpp` |
| G5 Mesures | Voir §11 |
