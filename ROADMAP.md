# Feuille de route CDF

Ce document décrit les évolutions prévues pour l'encodeur. Il part de l'état du code
décrit dans [ARCHITECTURE.md](ARCHITECTURE.md) (les numéros §6.n renvoient à sa
liste de bogues) et organise le travail en deux modes d'encodage, qui partagent un
même socle :

- **Mode « au mieux »** (best effort) : l'encodeur accepte n'importe quelle image et
  minimise l'erreur. C'est le mode actuel, à améliorer. Il reste utile pour les
  images qu'on ne veut ou ne peut pas modifier, et pour les aperçus rapides.
- **Mode « garanti »** : l'image doit respecter un contrat (taille des détails,
  densité des zones). S'il est respecté, le rendu GPU est exact à la bande
  d'antialiasing près. Sinon, l'encodeur dit où le contrat est violé et peut
  **corriger l'image** pour qu'elle le respecte, en rendant compte de chaque
  modification.

Vocabulaire repris d'ARCHITECTURE.md : HR (image source), LR (textures), f (facteur
de réduction), N (nombre de couches), zone ou cluster (région connexe d'une seule
couleur). Deux termes nouveaux :

| Terme | Sens |
|---|---|
| **Cellule** | carré délimité par 4 centres de texels voisins (f×f pixels HR). Tout point d'une cellule est décodé à partir de ces 4 texels seulement, dans chaque couche (filtrage bilinéaire). |
| **Fenêtre d'un texel** | union des 4 cellules qui partagent ce texel : 2f×2f pixels HR centrés sur le texel (8×8 pour f=4). |

---

## Phase 0 — Socle commun

Préalable à tout le reste : sans mesure versionnée, aucune amélioration n'est
démontrable.

### 0.1 Banc de mesure

- **Décodeur logiciel** : reproduction exacte du shader de la démo (filtrage
  bilinéaire, composition de l'avant vers l'arrière, dernière couche opaque, même
  bande d'antialiasing). Il produit l'image décodée à la résolution HR.
- **Métriques** :
  - part de pixels en forte erreur (écart ≥ 48/255 sur une composante) ;
  - part de pixels « sans couche » (aucune couche au-dessus du seuil) ;
  - PSNR ;
  - erreur par couleur de référence, comme le tableau d'ARCHITECTURE.md.

  Elles sont calculées hors bande d'antialiasing et sur l'image entière.
- **Corpus** : `patrick_star_512` dans les deux sens de lecture, des formes simples
  (disque, drapeau, damier), des cas pièges (traits de 1 à 4 px, jonctions en croix,
  roue à rayons impairs) et une image bruitée.
- **Non-régression** : sortie octet pour octet tant qu'un changement est censé ne
  rien modifier, sinon comparaison des métriques. Intégration à CTest.

### 0.2 Corrections directes (bogues §6)

Chaque correction se fait en quelques lignes, avec un test dédié :

- §6.1 : facteurs largeur/hauteur inversés dans `extractCluster` ;
- §6.2 : `m_layer == 0` ;
- §6.3 : le pourcentage affiché est la moitié du taux réel ;
- §6.7 : adjacences non comparées sur la dernière rangée et la dernière colonne, et
  sortie de 1 texel de large ou de haut ;
- §6.8 : contrôles de l'API (dimensions nulles, buffer d'entrée nul, `const char*`
  pour les messages) ;
- §6.9 : codes de retour et fuites du tester ;
- §6.11 : descripteur TGA (orientation, 8 bits d'alpha) et lecture de l'orientation
  en entrée ;
- §6.12 : lecture RLE.

Prévoir aussi la lecture directe des PNG (voir les questions ouvertes).

### 0.3 Performances

Les identifiants de clusters se suivent (0 à C−1). On remplace donc les `std::map`
et `std::set` par des tableaux indexés, et les ensembles de couches par un tableau
`couche[cluster]`. Tout le pipeline devient en O(pixels × N). Objectif : un facteur
10 à 100 sur une image 2048², à mesurer avec le banc.

---

## Phase 1 — Mode « au mieux »

Les propositions sont classées par gain attendu. Ces gains sont estimés à la lecture
du code et seront à confirmer avec le banc de mesure.

### B1. Découper l'image sur la couleur, pas sur la luminance

**Problème.** `computePseudoLuminosity` regroupe les pixels sur `(R+2G+B)/4`
quantifié à 64 niveaux. Deux couleurs différentes de même luminance (un rouge et un
vert, par exemple) forment un seul cluster. Leur frontière n'est pas codée dans
l'alpha : elle ne vient que de l'interpolation des couleurs RGB, donc elle est floue
à l'échelle du texel.

**Proposition.** Découper sur la couleur :

- soit l'égalité exacte des couleurs, pour les images à palette ;
- soit un seuil de distance perceptuelle (ΔE dans l'espace Lab) ;
- soit une quantification de palette (median cut ou k-means dans Lab), dont le
  nombre de couleurs est réglable.

### B2. Traiter les pixels antialiasés comme de la couverture

**Problème.** Les pixels intermédiaires des contours forment des micro-clusters
(13 556 clusters sur l'image de démo). Ils encombrent le graphe et créent des
conflits artificiels (§6.6).

**Proposition.** Repérer les pixels dont la couleur est un mélange de deux zones
voisines A et B : ils se trouvent sur le segment AB dans l'espace des couleurs, à un
seuil près. On les rattache à la zone majoritaire, et le coefficient de mélange donne
la couverture. Cette couverture sert ensuite à placer la frontière avec une
précision inférieure au pixel (B3). Ce qui produit aujourd'hui des conflits devient
un gain de précision. L'alpha de l'image source (§6.5) se traite de la même façon,
comme une couverture sur l'arrière-plan.

### B3. Distances exactes, mesurées sur la vraie frontière

**Problème.** La distance de Chamfer 3/4 est une approximation. La frontière est
placée environ un demi-pixel HR à l'intérieur de la zone (§6.4), et le `+2` est une
correction empirique.

**Proposition.**

- Calculer une transformée de distance euclidienne exacte en temps linéaire
  (Felzenszwalb et Huttenlocher), signée, en flottant, avant la quantification sur
  8 bits.
- Mesurer la distance à la frontière située *entre* deux pixels, déplacée selon la
  couverture issue de B2. On supprime alors le `+2` et le `TODO` « avg could be an
  error ».
- Échantillonner la distance exacte au centre du texel, au lieu de faire la moyenne
  de 4 pixels.
- Exposer la pente (unités d'alpha par texel) comme paramètre, calée sur la bande
  d'antialiasing du shader.

### B4. Graphe de conflits exact

**Problème.** Un arc existe aujourd'hui quand deux clusters sont présents dans des
tuiles voisines. Le poids est un nombre de cooccurrences, qui ne représente pas
l'erreur visible.

**Proposition.** Utiliser le modèle des cellules et des texels, partagé avec le mode
garanti (G1). Deux clusters sont en conflit dans une couche s'ils ont tous les deux
besoin d'un même texel de cette couche, c'est-à-dire s'ils sont présents dans des
cellules qui partagent ce texel. Le poids d'un arc est le nombre de pixels HR qui
seraient mal décodés si les deux clusters partageaient une couche. On le calcule à
partir des cellules concernées.

### B5. Affectation aux couches

L'algorithme glouton actuel fait une seule passe, sans remise en cause ni prise en
compte de l'ordre des couches. Quatre améliorations, cumulables :

1. **DSATUR pondéré.** On choisit à chaque étape le cluster le plus contraint : celui
   qui touche le plus de couches déjà occupées par ses voisins, puis celui dont les
   arcs pèsent le plus. Cela remplace le tri fixe par somme des poids.
2. **Recherche locale.** On déplace un cluster vers une autre couche, ou on échange
   deux clusters, tant que l'erreur totale baisse (méthode de Kernighan-Lin, ou
   recherche tabou). La boucle s'arrête sur un budget de temps ou quand plus rien ne
   s'améliore. Une fois les micro-clusters éliminés (B2), le graphe est petit et ce
   coût devient négligeable.
3. **Tenir compte de l'occultation.** Là où une couche avant est opaque, le contenu
   des couches arrière n'est pas visible. Ces pixels deviennent « indifférents » pour
   les couches arrière : leur champ de distance peut y prendre la valeur qui
   l'arrange. Concrètement, la transformée de distance d'une couche k traite les
   pixels des couches 0 à k−1 comme indifférents, et deux clusters arrière peuvent
   avoir leur frontière sous un cluster avant. Il faut affecter les couches de
   l'avant vers l'arrière, puisque l'indifférence dépend des couches déjà placées.
4. **Dernière couche à part.** Elle est toujours opaque, son alpha ne sert à rien. Un
   conflit entre deux de ses clusters donne une frontière floue (interpolation RGB),
   pas un pixel faux. Ce conflit doit avoir son propre coût, et cette couche doit
   recevoir en priorité les grandes zones aux bords simples, comme le fond. Son canal
   alpha est libre et pourra servir plus tard.

Le résultat de B5 sert aussi de point de départ au solveur exact du mode garanti
(G4).

### B6. Shader

- Calculer la largeur de la bande d'antialiasing avec `fwidth`, à partir de la pente
  connue (B3). Le rendu est alors net quel que soit le zoom.
- Remettre en option l'affichage en magenta des pixels sans couche, comme outil de
  diagnostic.

---

## Phase 2 — Mode garanti

### G1. Modèle formel

Pour chaque couche k, chaque texel t a **un propriétaire** : une zone, ou personne.
Une cellule s'affiche correctement si :

- **(a) Propriété** : chaque zone présente dans la cellule dispose d'une couche dont
  les 4 texels de la cellule lui appartiennent tous. Une couche dont les 4 texels
  n'ont pas le même propriétaire mélange deux champs de distance ou deux couleurs, et
  ne peut servir qu'à des points situés loin de toutes ces zones.
- **(b) Forme** : dans cette couche, la frontière de la zone à l'intérieur de la
  cellule peut être représentée par l'interpolation bilinéaire d'un seul champ de
  distance. En pratique : un seul bord, à peu près droit.
- **(c) Couverture** : la dernière couche est toujours visible. Dans chaque cellule,
  soit elle porte une des zones de la cellule, soit les couches avant couvrent
  entièrement la cellule. Ce point est à préciser pour la bande d'antialiasing.

Une zone **n'a pas de couche fixe**. Elle peut changer de couche d'une région de
l'image à l'autre. Sur les texels où elle change, elle occupe deux couches à la fois.

### G2. Le contrat

Le contrat porte sur l'image après découpage en zones (B1 et B2). Pour N couches et
un facteur f :

- **R1. Taille des détails.** Chaque zone est inchangée par une ouverture
  morphologique avec un disque de diamètre d. Cette règle impose à la fois une
  largeur minimale d et des angles arrondis d'un rayon d'au moins d/2. Il faut
  d ≥ f au minimum. La valeur exacte est à caler par l'expérience (G5) : une bande en
  diagonale peut avoir ses deux bords dans une même cellule jusqu'à une largeur de
  f√2.
- **R2. Densité.** Chaque fenêtre de texel (2f×2f pixels HR) contient au plus K zones
  distinctes, avec K = N ou K = N−1 (voir G5).

On compte par fenêtre de texel et non par cellule. Exemple : quatre zones qui se
rejoignent en croix exactement sur un centre de texel. Chaque cellule ne contient
qu'une zone, mais ce texel doit servir les quatre, donc il faut 4 couches.

Pour l'utilisateur, avec f=4 et N=3 : « chaque zone fait au moins d pixels de large,
et chaque carré de 8×8 pixels aligné sur la grille des texels contient au plus K
couleurs ».

**Garantie visée.** Si R1 et R2 sont respectés, l'encodeur trouve toujours une
solution, et l'image décodée est identique à la source hors de la bande
d'antialiasing (à ±½ pixel sur les frontières).

### G3. Vérificateur

Il prend une image, f, N et le paramètre d, et produit :

- une **carte des violations**, sous forme d'image en surimpression : zones trop
  fines (R1), fenêtres trop denses (R2, avec le nombre de zones) ;
- un **rapport** : nombre de violations par règle, zones concernées, et réglages qui
  suffiraient (f plus petit, N plus grand).

Il doit être rapide (linéaire) et servir aussi en outil indépendant, avant tout
encodage. C'est la première brique à livrer du mode garanti.

### G4. Solveur exact

**Variables.** Pour chaque cellule, l'affectation de ses zones à des couches (une
injection, ou plus si une zone change de couche).

**Contraintes.** Un seul propriétaire par texel et par couche, plus (a), (b) et (c)
de G1. Chaque cellule n'a que peu de choix possibles (au plus N! affectations pour
N zones), et les contraintes ne relient que des cellules voisines.

**Résolution.**

- Partir de la solution de B5, ramenée au niveau des cellules.
- Réparer les conflits restants par une recherche avec retour arrière, limitée aux
  composantes du graphe des cellules en conflit.
- Si ce n'est pas suffisant, encoder le problème pour un solveur SAT. On n'ajoute
  cette dépendance que si le banc de mesure montre qu'elle est nécessaire.

En cas d'impossibilité, le solveur renvoie un **noyau de conflit** : l'ensemble
minimal de cellules qui empêche une solution. Ce noyau sert à la correction (G6).

Les textures sont ensuite écrites avec le calcul de distance de B3, mais pour chaque
couche on ne regarde que les zones auxquelles appartiennent ses texels.

### G5. Prouver ou mesurer la garantie

R2 avec K = N **ne garantit pas** qu'une solution existe, à cause des contraintes qui
bouclent. Exemple : une zone entourée d'un anneau de 5 zones (une roue à rayons en
nombre impair). Chaque fenêtre n'y voit que 3 zones, mais affecter une couche fixe à
chaque zone en demande 4.

Le changement de couche (G1) contourne ce problème, mais il coûte une couche en plus
sur les texels où il a lieu. Il doit donc se faire dans des fenêtres qui ont de la
marge. C'est pour ça que la valeur sûre de K est peut-être N−1.

Travail à faire :

1. Construire un générateur de cas pièges : roues de taille impaire, jonctions en
   croix, anneaux concentriques, mosaïques saturées.
2. Lancer le solveur exact sur ces cas et sur des images aléatoires qui respectent R1
   et R2, pour K = N puis K = N−1.
3. Selon le résultat : écrire une preuve si elle est à portée (le problème est local
   et a une structure de grille), ou fixer K par l'expérience et documenter les
   contre-exemples.
4. Caler d (R1) par la même méthode : la largeur minimale de trait encore décodée
   sans erreur, pour chaque orientation.

Tant que ce point n'est pas réglé, le mode garanti s'appuie sur le solveur : le
contrat sert de règle pour l'utilisateur, et c'est le succès du solveur qui fait foi.

### G6. Correction de l'image

Quand l'image ne respecte pas le contrat, l'encodeur propose une version corrigée.
Le principe directeur : **ne jamais modifier l'image en silence.** Chaque correction
est reportée, et l'utilisateur choisit la politique.

Étapes, dans l'ordre :

1. **Simplification.** Découpage en zones (B1), rattachement des pixels antialiasés
   (B2), réduction de la palette si un nombre maximal de couleurs est demandé.
2. **Taille (R1).** Pour chaque zone trop fine ou trop petite, deux choix :
   - **épaissir** la zone jusqu'à la largeur d. Elle reste visible, mais déborde sur
     ses voisines. Ce choix convient aux traits et aux contours.
   - **supprimer** la zone en la fusionnant dans sa voisine la plus proche en
     couleur. Ce choix convient aux taches et aux petits détails.

   Politique par défaut : épaissir si la zone est allongée (rapport longueur/largeur
   élevé) et contrastée, supprimer si sa surface est sous un seuil. La politique est
   réglable, et un masque de priorité peut protéger des zones choisies.
3. **Densité (R2).** Dans chaque fenêtre trop dense, fusionner la zone la moins
   importante dans une voisine. L'importance tient compte de la surface, du
   contraste avec la voisine et du masque de priorité. On recommence jusqu'à ce que
   la fenêtre respecte la règle. Variante moins destructrice, à évaluer : déplacer
   localement une jonction de quelques pixels pour qu'elle quitte la fenêtre.
4. **Échec du solveur.** Appliquer l'étape 3 au noyau de conflit renvoyé par G4.
5. **Vérification.** Relancer le vérificateur (G3) : l'image corrigée doit respecter
   le contrat.

Sorties :

- l'image corrigée, qu'on peut réutiliser comme nouvelle source ;
- une carte des différences avec l'original ;
- un rapport des modifications : zones fusionnées ou épaissies, pixels modifiés,
  écart de couleur maximal ;
- une suggestion de réglage quand elle évite toute modification (« sans correction
  avec f=2 » ou « avec N=4 »).

La correction est déterministe : même image et même réglage donnent le même
résultat.

### G7. API

`EncodeConfiguration` gagne :

- le **mode** : au mieux, garanti avec refus si le contrat est violé, ou garanti avec
  correction ;
- les **paramètres du contrat** (d, K) et la **politique de correction** (G6.2),
  avec un masque de priorité facultatif.

`EncodeResult` et les événements renvoient enfin des données (aujourd'hui, §5
d'ARCHITECTURE.md signale qu'ils n'en portent aucune) :

- la carte des violations ;
- l'image corrigée et le rapport des modifications ;
- les métriques d'erreur en mode au mieux.

Les messages passent en `const char*`, et la journalisation par `printf` est
remplacée par le callback.

---

## Ordre de réalisation

| Étape | Contenu | Dépend de | Livrable vérifiable |
|---|---|---|---|
| 1 | Phase 0 : banc de mesure, bogues §6, performances | — | métriques de référence du code actuel, tests CTest |
| 2 | B1, B2, B3 | 1 | gain mesuré sur le corpus, en particulier sur les traits fins |
| 3 | Modèle des cellules (G1) et vérificateur (G3) | 2 (zones propres) | carte des violations de `patrick_star` |
| 4 | B4, B5 (mode au mieux sur le nouveau modèle) | 3 | gain mesuré par rapport à l'étape 2 |
| 5 | Solveur exact (G4) et campagne G5 | 3, 4 | valeurs de K et de d établies, cas pièges documentés |
| 6 | Correction de l'image (G6) | 3, 5 | image corrigée encodée sans erreur, rapport des modifications |
| 7 | API (G7), shader (B6), démo mise à jour | 4, 6 | démo WebGL des deux modes |

On peut livrer et mesurer chaque étape séparément. Le mode au mieux s'améliore aux
étapes 2 et 4 même si le mode garanti n'aboutit pas.

---

## Questions ouvertes

- **Formats d'entrée.** Ajouter la lecture des PNG (par exemple avec `stb_image`,
  un seul en-tête, domaine public), ou garder le TGA et laisser la conversion à
  l'utilisateur ?
- **Dépendance SAT.** À n'ajouter que si la recherche avec retour arrière ne suffit
  pas (G4).
- **Langue.** ARCHITECTURE.md et ce document sont en français, le README et le code
  en anglais. Faut-il traduire ?
- **Valeurs de K et de d.** Elles seront fixées par G5. Tant que ce n'est pas fait,
  le contrat publié doit rester prudent (K = N−1, d = f√2).
- **Couleurs non unies.** Les dégradés et les photos sont hors du périmètre des deux
  modes. Une couche de détail à basse fréquence pourrait les traiter, mais ce n'est
  pas prévu.
