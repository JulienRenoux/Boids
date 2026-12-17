# Étude comparative et empirique des mécanismes de parallélisme dans Unreal Engine appliqués à la simulation de systèmes émergents

## Introduction

La simulation de comportements collectifs, comme les volées d'oiseaux ou les bancs de poissons, repose sur des interactions locales entre agents. Le modèle des Boids de Craig Reynolds [1] applique trois règles, séparation, alignement et cohésion, à chaque agent en fonction de ses voisins. Dans son implantation directe, chaque boid examine l'ensemble des autres boids à chaque pas de temps. Le coût est quadratique en fonction du nombre d'agents et devient un goulot d'étranglement pour le processeur lorsque la population augmente.

Unreal Engine propose plusieurs mécanismes de parallélisme, notamment `ParallelFor` et `ParallelForWithTaskContext` dans le Task Graph, le framework Mass et les compute shaders exécutés via le Render Dependency Graph (RDG). La documentation technique décrit ces outils séparément. Les comparaisons quantitatives sur une même charge de simulation restent limitées, en particulier lorsque le rendu et la simulation partagent le même frame budget. Une modification du temps de simulation n'a d'effet sur le temps de frame que si elle se situe dans la partie de la frame qui limite le débit.

L'objectif principal de cette étude est d'évaluer empiriquement l'impact des mécanismes de parallélisme d'Unreal Engine sur les performances d'une simulation de Boids. Cet objectif se décompose en cinq sous-objectifs:

1. Identifier et catégoriser les mécanismes de parallélisme natifs applicables aux simulations d'agents.
2. Développer une implantation séquentielle naïve servant de référence.
3. Implémenter plusieurs variantes CPU et GPU de l'algorithme des Boids.
4. Mesurer les gains de performance selon plusieurs échelles de population.
5. Formuler des recommandations de conception pour le choix des architectures parallèles.

La démarche expérimentale comporte trois phases. La première est une revue de la littérature consacrée au modèle des Boids, aux approches parallèles et aux implantations GPU existantes [1], [4], [7], [8], [9], [10]. La deuxième couvre l'implémentation du prototype sous Unreal Engine 5.8.3 sur Linux, avec une version séquentielle puis six variantes parallèles. La troisième est l'analyse comparative des temps de calcul CPU, des temps GPU et des temps de frame pour des populations allant de 500 à 100 000 boids.

Le projet est organisé en deux modules C++. `BoidsUnreal` contient la logique de simulation, les réglages, le visualiseur instancié, le HUD et le sous-système de benchmark. `BoidsShaders` déclare les shaders globaux utilisés par la version GPU. Le point d'entrée de la simulation est `UBoidManager`, un `UTickableWorldSubsystem` qui lit le Data Asset `DA_BoidsSettings`, met à jour les paramètres d'exécution et pilote la simulation CPU ou GPU à chaque frame.

La capture ci-dessous montre le mode `FlatGridParallel` avec 20 000 boids pendant 20 secondes.

![Capture du mode FlatGridParallel avec 20 000 boids](capture_flatgridparallel_20000.gif)

## Boids

### Modèle de Reynolds

$$
\begin{aligned}
\mathcal{N}_i &= \left\{ j \neq i : \lVert \mathbf{p}_i - \mathbf{p}_j \rVert \leq r \right\}, \\
\mathbf{S}_i &= \frac{1}{\mathcal{k}_s}  \sum_{j \in \mathcal{N}_i} \frac{\mathbf{p}_i - \mathbf{p}_j}{\lVert \mathbf{p}_i - \mathbf{p}_j \rVert^2}, \\
\mathbf{A}_i &= \frac{1}{\lvert \mathcal{N}_i \rvert} \sum_{j \in \mathcal{N}_i} \mathbf{v}_j - \mathbf{v}_i, \\
\mathbf{C}_i &= \frac{1}{\lvert \mathcal{N}_i \rvert} \sum_{j \in \mathcal{N}_i} \mathbf{p}_j - \mathbf{p}_i, \\
\mathbf{v}_i(t+\Delta t) &= \operatorname{clamp}\left( \mathbf{v}_i(t) + w_s \mathbf{S}_i + w_a \mathbf{A}_i + w_c \mathbf{C}_i,\, v_{\min},\, v_{\max} \right), \\
\mathbf{p}_i(t+\Delta t) &= \mathbf{p}_i(t) + \Delta t\,\mathbf{v}_i(t+\Delta t).
\end{aligned}
$$

**Nomenclature**

| Terme | Signification |
| --- | --- |
| $\mathcal{N}_i$ | Ensemble des voisins du boid $i$ |
| $r$ | Rayon de voisinage (`NeighbourDistanceCheck`, 500 par défaut) |
| $\mathbf{p}_i, \mathbf{p}_j$ | Positions des boids $i$ et $j$ dans le monde |
| $\mathbf{v}_i, \mathbf{v}_j$ | Vélocités des boids $i$ et $j$ |
| $k_s$ | Constante de séparation ($10^{-4}$), les boids proches se repoussent d'avantage |
| $\mathbf{S}_i$ | Force de séparation : somme des répulsions exercées par les voisins, dirigées du voisin vers le boid $i$ |
| $\mathbf{A}_i$ | Force d'alignement : écart entre la vélocité moyenne des voisins et la vitesse courante du boid |
| $\mathbf{C}_i$ | Force de cohésion : écart entre la position moyenne des voisins et la position courante du boid |
| $w_s, w_a, w_c$ | Poids des forces de séparation, d'alignement et de cohésion (`SeparationWeight`, `AlignmentWeight`, `CohesionWeight`) |
| $v_{\min}, v_{\max}$ | Bornes de vitesse minimale et maximale pour un boid (`VMin`, `VMax`) |
| $\Delta t$ | Pas de temps écoulé depuis la frame précédente |

Le modèle retenu suit les trois règles classiques décrites par Reynolds [1]. Pour un boid donné, la séparation additionne une force de répulsion dirigée des voisins proches vers le boid. Le code utilise `DistanceToNeighbor / (VectorLength * 0.0001f)`, où `DistanceToNeighbor` est le vecteur du voisin vers le boid et `VectorLength` sa longueur au carré. Cette formulation équivaut à une répulsion en 1/d² multipliée par un facteur constant de 10 000.

L'alignement calcule la moyenne des vitesses des voisins, puis soustrait la vitesse courante du boid. La cohésion calcule la moyenne des positions des voisins, puis soustrait la position courante. Les trois vecteurs sont pondérés par `SeparationWeight`, `AlignmentWeight` et `CohesionWeight` et additionnés à la vitesse courante.

Deux corrections s'ajoutent au calcul. Si la nouvelle vitesse est presque nulle, une direction aléatoire est tirée dans un cône de 180 degrés autour de la direction courante, avec une norme égale à `VMin`. La fonction `ApplyWorldBoundaries` ajoute une poussée vers le centre de la boîte englobante lorsque le boid se trouve dans la zone tampon périphérique ou à l'extérieur. La vitesse est finalement bornée entre `VMin` et `VMax`, puis la position est intégrée par `Position += Velocity * DeltaTime`.

La détection de voisinage compare la distance au carré à `NeighbourDistanceCheck * NeighbourDistanceCheck`. Un boid n'est jamais considéré comme son propre voisin. Le calcul ne comporte ni collisions physiques, ni obstacle, ni requête de navigation. Les collisions entre acteurs ont été retirées pendant le projet et les boids sont rendus par des instances sans collision.

### Paramètres

Les valeurs par défaut sont définies dans `UBoidsSettings` et peuvent être modifiées dans le Data Asset `DA_BoidsSettings`.

| Paramètre | Valeur par défaut | Rôle |
| --- | ---: | --- |
| `VMin` | 500 | Vitesse minimale après bornage |
| `VMax` | 1000 | Vitesse maximale après bornage |
| `NeighbourDistanceCheck` | 500 | Rayon de voisinage |
| `WorldEdgeBuffer` | 200 | Largeur de la zone de correction aux frontières |
| `SeparationWeight` | 1 | Poids de la séparation |
| `AlignmentWeight` | 1 | Poids de l'alignement |
| `CohesionWeight` | 1 | Poids de la cohésion |
| `BoidsToSpawn` | 50 | Nombre de boids |
| `WorkMode` | `Sequential` | Mode de simulation |

Les paramètres sont relus à l'exécution. Une sauvegarde du Data Asset dans l'éditeur déclenche `OnSaved`, qui appelle `UBoidManager::ApplySettings`. La variable console `Boids.WorkModeOverride` permet de forcer le mode de simulation sans modifier l'asset. La valeur `-1` réactive le mode configuré dans le Data Asset. Le HUD affiche le mode actif et le nombre de boids simulés.

### Intégration dans le projet

La simulation CPU est isolée dans la structure `FBoidsCPUSim`. Elle conserve les positions et les vitesses dans des `TArray<FVector>` et expose une méthode `Step` qui aiguille vers l'une des six implantations CPU. Les paramètres de simulation sont transmis dans une structure `FParameters`, ce qui sépare les réglages du code de calcul.

Le rendu utilise `ABoidsInstancedVisualizer`, qui contient un `UInstancedStaticMeshComponent`. Chaque boid correspond à une instance de mesh. Les transformations sont construites à partir des positions et des vitesses, avec une rotation alignée sur la direction du mouvement. L'orientation provient soit du mesh de `ABoid`, soit d'un cône par défaut. Le composant est configuré sans collision, sans ombre et sans contribution à la navigation. Les transformations sont envoyées par `BatchUpdateInstancesTransforms`.

La version GPU est gérée par `FBoidsGPUSim`. Elle envoie une commande de rendu par frame, exécute le graphe de compute shaders sur le thread de rendu (Render Dependency Graph) et récupère les résultats de manière asynchrone. Le visualiseur reçoit les états GPU issus du dernier readback disponible.

Le sous-système `UBoidsBenchmarkSubsystem` pilote les mesures automatisées lorsque l'application est lancée avec l'argument `-BoidsBenchmark`. Il lit la liste des couples mode et population dans `Config/DefaultGame.ini` et il écrit les résultats dans `benchmark_data.csv`. Le script `Tools/generate_benchmark_graph.py` produit `benchmark_graph.png` à partir de ce CSV. Le script `Tools/run_benchmark.sh` enchaîne la compilation en version test qui la version la plus optimisée qui supporte les stats pour les mesures, le cook, le staging Linux et l'exécution du benchmark.

## Journal

Le tableau suivant reprend les étapes du projet dans l'ordre chronologique.

| Semaine | Étape | Résultat |
| --- | --- | --- |
| 09-16 | Revue de littérature | Recensement des références sur les Boids, le parallélisme et les implantations GPU |
| 09-23 | Analyse des approches | Analyse des approches non naïves disponibles dans Unreal Engine |
| 09-30 | Environnement | Installation d'Unreal Engine sous Linux et création du dépôt GitHub |
| 10-07 | Architecture | Séparation entre les boids, le gestionnaire de simulation et le monde |
| 10-14 | Version naïve | Première simulation fonctionnelle et réglages modifiables à l'exécution |
| 10-21 | Refactoring | Réutilisation des voisinages et nettoyage de la version naïve |
| 11-04 | Frontières | Ajout et validation de la boîte de délimitation du monde |
| 11-11 | Parallélisme CPU | Ajout de `ParallelFor` et bascule à l'exécution entre séquentiel et parallèle |
| 11-18 | Paramètres | Expérimentation sur les poids et les paramètres des Boids |
| 11-25 | Tableaux plats | Ajout du mode `ParallelFlat` avec espace linéaire de paires |
| 12-02 | Partition spatiale | Première grille spatiale avec listes par cellule |
| 12-09 | Optimisation | Retrait des collisions, implémentation counted grid, préparation de la version GPU |
| 12-11 | GPU | Premier compute shader fonctionnel, puis passage complet sous RDG. Rédaction rapport. |
| 12-15 | Benchmark | Intégration du benchmark, des statistiques GPU et des sorties CSV et graphique. Rédaction rapport.|

### Utilisation d'outils d'IA générative

Le modèle de langage DeepSeek V4.1 Flash a été utilisé comme assistant de développement. L'auteur demeure responsable de l'architecture, des choix techniques et de la validité des résultats. Chaque proposition générée a été relue, compilée et vérifiée par l'exécution de la simulation et des benchmarks.

| Tâche | Outil | Utilisation de l'IA | Validation |
| --- | --- | --- | --- |
| Implémentation C++ de la simulation CPU | DeepSeek V4.1 Flash | Génération et refactoring du code des modes `Sequential`, `Parallel` et `ParallelFlat`, incluant le calcul des trois règles, les corrections de frontière et le bornage de vitesse | Relecture du code, compilation et comparaison des temps mesurés |
| Implémentation C++ de la grille spatiale | DeepSeek V4.1 Flash | Aide à l'écriture de la grille uniforme (`SpatialParition`, `FlatGrid` et `FlatGridParallel`) : comptage, somme préfixe, répartition et parcours des 27 cellules voisines | Relecture des structures de données, vérification de la couverture du voisinage et mesures de performance |
| Compute shaders et passes RDG | DeepSeek V4.1 Flash | Aide à la rédaction de `BoidsGrid.usf` et de l'orchestration RDG du mode `GPUCompute` : clear, comptage, scan, répartition et calcul des forces | Compilation des shaders, validation visuelle de la simulation et mesure des temps GPU par timestamp |
| Script de benchmark | DeepSeek V4.1 Flash | Génération du script `Tools/generate_benchmark_graph.py` et aide à l'écriture du sous-système de benchmark | Vérification des colonnes du CSV, des statistiques calculées et des conditions expérimentales |
| Génération du graphique | DeepSeek V4.1 Flash | Aide à la production de `benchmark_graph.png` à partir de `benchmark_data.csv` (temps CPU, temps GPU, FPS et zoom sur les grandes populations) | Contrôle visuel du graphique et comparaison avec les valeurs brutes du CSV |

## Versions de l'algorithme

Le projet comporte sept modes de simulation, exposés par l'énumération `EBoidsWorkMode`.

| Mode | Index | Représentation | Parallélisme | Mise à jour |
| --- | ---: | --- | --- | --- |
| `Sequential` | 0 | Tableaux de positions et de vitesses | Aucun | Séquentielle, en place |
| `Parallel` | 1 | Tableaux de positions et de vitesses | `ParallelFor` sur les boids | Différée après calcul |
| `ParallelFlat` | 2 | Boucle de paires aplatie | `ParallelForWithTaskContext` sur N × N | Différée après calcul |
| `SpatialParition` | 3 | `TArray<TArray<int32>>` par cellule | Aucun | Séquentielle, en place |
| `FlatGrid` | 4 | Grille uniforme en tableau trié | Aucun | Différée après calcul |
| `FlatGridParallel` | 5 | Grille uniforme en tableau trié | `ParallelFor` sur les cases triées | Différée après calcul |
| `GPUCompute` | 6 | Compute shaders RDG | Groupes de 256 threads | Sur GPU |

### Sequential

`SequentialWork` parcourt les boids dans l'ordre du tableau. Pour chaque boid, il parcourt tous les autres boids, filtre les voisins par distance au carré et accumule séparation, alignement et cohésion. Le calcul produit une nouvelle vitesse, applique le repli aléatoire, la correction de frontière et le bornage de vitesse, puis appelle immédiatement `MoveBoid`.

La mise à jour est effectuée en place. Les boids situés plus loin dans le tableau lisent donc les positions et les vitesses déjà modifiées par les boids précédents. La complexité est O(N²) et le coût par boid augmente avec le carré de la population.

### Parallel

`ParallelWork` utilise `ParallelFor` sur l'intervalle `0..N`. Chaque tâche calcule la nouvelle vitesse d'un boid à partir des tableaux `CPUPositions` et `CPUVelocities`, qui restent en lecture seule pendant le calcul. Les résultats sont écrits dans un tableau `NewVelocities`. Une boucle séquentielle applique ensuite `MoveBoid` pour tous les boids.

Le découpage sur les boids évite les verrous et les écritures concurrentes. La complexité reste O(N²), mais le travail est réparti sur les threads disponibles. La boucle d'intégration finale reste séquentielle.

### ParallelFlat

`ParallelWorkFlat` transforme le double parcours des boids en un espace linéaire de N × N indices. `ParallelForWithTaskContext` traite ces indices par lots. Chaque contexte de tâche possède un tableau d'accumulateurs de taille N, décrit par `FBoidPartialSums`. Pour une paire `(i, j)`, la tâche vérifie le voisinage et ajoute les contributions dans l'accumulateur du boid `i`.

Une phase séquentielle fusionne ensuite les tableaux partiels de tous les contextes. Un second `ParallelFor` normalise les accumulations, applique les poids, le repli aléatoire, les frontières et le bornage. Une boucle finale met à jour les positions.

Cette variante augmente le parallélisme du parcours de paires. Elle ajoute en contrepartie une allocation de N accumulateurs par contexte et une fusion de l'ensemble des contextes. Sur les mesures réalisées, ce surcoût dépasse le gain de parallélisme par rapport à `Parallel`.

### SpatialParition

`SpatialParitionWork` construit une grille uniforme tridimensionnelle. La taille de cellule est `max(1, ceil(NeighbourDistanceCheck))`. La dimension de la grille est calculée à partir de l'étendue de la boîte englobante. Chaque cellule stocke une `TArray<int32>` d'indices de boids.

Pour chaque boid, le mode parcourt les 27 cellules voisines, filtre les indices par distance au carré et accumule les trois forces. La mise à jour est effectuée en place dans la boucle des boids. Cette implantation réduit le nombre de candidats examinés par rapport au parcours complet, au prix d'allocations par cellule et d'un accès mémoire dispersé. Le commentaire présent dans le code source signale une localité de cache insuffisante et une pression mémoire liée aux tableaux dynamiques.

### FlatGrid

`FlatSpatialGrid` remplace les listes par cellule par une structure contiguë fondée sur un tri par comptage. La configuration est fournie par `FBoidsGridConfig`. Si le nombre de cellules par axe dépasse `MaxGridSize = 128`, la taille de cellule est augmentée pour respecter la limite, ce qui ne remet pas en cause la couverture du rayon de voisinage.

La construction comporte trois étapes. La première compte les boids par cellule dans `CellStarts`. La deuxième effectue une somme préfixe exclusive pour transformer les comptes en offsets de début. La troisième répartit les indices dans `Items` à l'aide de curseurs `Cursors`. Les tampons sont conservés et réutilisés entre les frames lorsque la configuration ne change pas.

Après la construction, les états des boids sont copiés dans `FlatGridSortedStates`, dans l'ordre des cellules. Cette copie aligne position, vitesse et indice original dans un tableau contigu. Le calcul des forces parcourt la grille triée, puis `IntegrateFlatGrid` écrit les nouvelles vitesses et positions dans les tableaux d'origine. La recherche de voisins utilise les 27 cellules autour de la position du boid. La taille de cellule étant supérieure ou égale au rayon de voisinage, cette couronne contient tous les voisins pertinents.

### FlatGridParallel

`FlatGridParallelWork` réutilise la construction et le tri de `FlatGrid`, qui restent séquentiels. La boucle de calcul des vitesses est remplacée par un `ParallelFor` sur les cases du tableau trié. Chaque tâche lit `FlatGridSortedStates`, qui est immuable pendant le calcul, et écrit dans `FlatGridNewVelocities` à sa case dédiée. L'intégration et la mise à jour des boids restent séquentielles.

La préparation de la grille, qui comprend le comptage, la somme préfixe, la répartition et la copie triée, n'est pas parallélisée. La phase de calcul des forces est la partie parallèle. Cette séparation explique une partie de la différence entre `FlatGrid` et `FlatGridParallel` lorsque la population augmente.

### GPUCompute

La version GPU déplace l'ensemble du pas de simulation dans des compute shaders déclarés dans `Source/BoidsShaders` et implémentés dans `Shaders/BoidsGrid.usf`. Le chemin d'une frame comprend sept passes:

1. `BoidsGridClear` remet à zéro les comptes et les curseurs de cellule.
2. `BoidsGridCount` compte les boids par cellule avec des ajouts atomiques.
3. `BoidsGridScanBlocks` calcule une somme préfixe par bloc de 256 cellules dans une mémoire partagée.
4. `BoidsGridScanBlockTotals` calcule les totaux des blocs dans un seul groupe de 256 threads.
5. `BoidsGridAddOffsets` ajoute les offsets de blocs aux débuts de cellule.
6. `BoidsGridScatter` répartit les indices et les états des boids dans les tableaux triés avec des curseurs atomiques.
7. `BoidsGridCompute` recherche les voisins dans les 27 cellules, applique les trois règles, la correction de frontière et le bornage, puis écrit position et vitesse dans le tampon de sortie.

Les états GPU sont stockés dans une structure de 32 octets, `FBoidGPUData`, composée de deux `float4` pour la position et la vitesse. Trois tampons d'état sont conservés et utilisés en alternance. Les tampons de grille sont créés lors de la première frame, puis réutilisés tant que le nombre de boids et la taille de grille restent identiques. Trois emplacements de readback permettent de récupérer l'état sans bloquer le thread de rendu. Lorsqu'aucun emplacement n'est libre, la copie est ignorée pour la frame courante plutôt que de provoquer une attente. Le temps GPU est mesuré par requêtes de timestamp encadrant l'exécution du graphe.

La grille GPU partage la configuration `FBoidsGridConfig` avec la grille CPU. La dimension maximale est également de 128 cellules par axe. La taille de cellule est fixée par `NeighbourDistanceCheck`. La version GPU conserve les mêmes règles et la même correction de frontière que la version CPU, avec des fonctions équivalentes dans le shader.

## Mesures

### Conditions expérimentales

Les mesures ont été réalisées sur la configuration matérielle et logicielle suivante.

| Élément | Valeur |
| --- | --- |
| Processeur | Intel Core i7-11700K, 8 coeurs, 16 threads, 3,60 GHz |
| Mémoire vive | 63 Go |
| Carte graphique | NVIDIA GeForce GTX 970, 4 Go |
| Pilote NVIDIA | 580.196.07 |
| Système | Ubuntu 24.04.5 LTS, noyau 6.8.0-155 |
| API graphique | Vulkan 1.3.275, RHI SM5 |
| Moteur | Unreal Engine 5.8.3 |

Le benchmark s'exécute sur un build Linux `Test` stagé, en fenêtre 1280 × 720. La synchronisation verticale est désactivée et `t.MaxFPS` est fixé à 0. Chaque cas commence par une phase de chauffe d'au moins 5 frames et 0,15 s. La mesure dure au moins 60 frames et 3 s, avec une durée maximale de 7,5 s. Chaque changement de mode ou de population réinitialise la simulation. Les valeurs reportées sont des moyennes par frame sur les frames mesurées. Les données brutes se trouvent dans `benchmark_data.csv` et le graphique dans `benchmark_graph.png`.

Les statistiques utilisées sont les suivantes.

| Mesure | Définition |
| --- | --- |
| `CPUBoidsMs` | Temps CPU mesuré dans `UBoidManager::Tick` autour du pas de simulation et de la mise à jour du visualiseur |
| `GPUBoidMs` | Temps GPU du graphe de simulation, mesuré par requêtes de timestamp en mode `GPUCompute` |
| `GPUTotalMs` | Temps GPU de la frame complète, issu des compteurs de cycles du RHI |
| `FrameMs` | Intervalle entre deux appels à `UBoidManager::Tick` |
| `FPS` | `1000 / FrameMs` moyen |

`CPUBoidsMs` inclut la préparation et l'envoi des transformations d'instances sur le thread principal pour les modes CPU. Pour le mode GPU, il inclut la soumission de la commande, la récupération éventuelle du readback et la mise à jour du visualiseur. Cette mesure représente donc le coût du chemin de simulation côté jeu, et non le seul temps du calcul des forces.

![Graphique des performances du benchmark](benchmark_graph.png)

*Figure 1. Temps CPU, temps GPU, FPS et zoom sur les populations de 50 000 à 100 000 boids.*

### Mesures à 10 000 boids

La version séquentielle atteint 104,802 ms par frame à 10 000 boids, soit 9,54 FPS. Le coût CPU passe de 0,413 ms à 500 boids à 103,832 ms à 10 000 boids. Entre 1 000 et 10 000 boids, pour un facteur 10 sur la population, le coût CPU est multiplié par 79,0, ce qui est proche d'une croissance quadratique.

`Parallel` réduit le coût CPU à 14,421 ms à 10 000 boids, soit un facteur 7,20 par rapport à `Sequential`, et porte le framerate à 42,33 FPS. Le gain reste inférieur au nombre de threads logiques disponibles, ici 16, en raison de la partie séquentielle, de la mise à jour du visualiseur, des coûts de synchronisation et de la pression sur le cache et la bande passante mémoire.

`ParallelFlat` est plus lent que `Parallel` sur tous les points mesurés. À 10 000 boids, il consomme 32,768 ms contre 14,421 ms pour `Parallel`, soit environ 2,3 fois plus. L'espace de travail par contexte de tâche et la fusion des accumulateurs annulent le gain attendu du découpage plus fin des paires.

Les deux modes à grille réduisent le coût CPU à 7,048 ms pour `SpatialParition` et 5,163 ms pour `FlatGrid`, soit respectivement 14,7 et 20,1 fois moins que `Sequential`. `FlatGridParallel` descend à 1,701 ms, soit 61,0 fois moins que `Sequential` et 3,0 fois moins que `FlatGrid`. À cette population, `FrameMs` reste compris entre 23,570 ms et 24,761 ms pour les cinq modes parallèles, ce qui montre que les écarts de temps de simulation inférieurs à environ 1 ms ont un effet limité sur le temps de frame. Le mode `GPUCompute` affiche un temps de simulation GPU de 0,379 ms et un coût CPU de 0,707 ms, pour une frame de 24,761 ms.

### Montée en charge

À 100 000 boids, `FlatGridParallel` conserve le coût CPU le plus faible parmi les modes CPU avec 21,605 ms. `FlatGrid` reste à 85,643 ms et `SpatialParition` à 142,277 ms. `FlatGrid` est 1,66 fois plus rapide que `SpatialParition` sur le coût CPU, et `FlatGridParallel` est 6,59 fois plus rapide que `SpatialParition` et 3,96 fois plus rapide que `FlatGrid`.

La croissance du coût entre 10 000 et 100 000 boids est inférieure à un facteur 10 pour plusieurs modes à grille: le coût CPU est multiplié par 20,2 pour `SpatialParition`, par 16,6 pour `FlatGrid`, par 12,7 pour `FlatGridParallel` et par 9,91 pour le chemin CPU de `GPUCompute`. Le temps de simulation GPU passe de 0,379 ms à 10 000 boids à 15,147 ms à 100 000 boids, soit un facteur 40,0. Cette croissance provient du nombre moyen de voisins par cellule, qui augmente avec la densité puisque le volume du monde et le rayon de voisinage sont fixes.

À 100 000 boids, les temps de frame des modes à grille et du mode GPU deviennent très proches du temps GPU total. `GPUCompute` réduit le coût CPU du chemin de simulation à 7,007 ms et exécute la simulation en 15,147 ms sur le GPU. Le temps GPU total atteint toutefois 118,696 ms et temps de frame 120,369 ms, soit 8,31 FPS. `FlatGridParallel` obtient 104,679 ms de frame et 9,55 FPS avec 21,605 ms de calcul CPU. `FlatGrid` obtient 104,795 ms de frame et 9,54 FPS. L'écart entre `GPUCompute` et `FlatGridParallel` sur le temps de frame, environ 15,7 ms, est du même ordre que le temps de simulation GPU de 15,147 ms. Le déplacement du calcul sur le GPU ajoute donc une charge à un GPU déjà limitant à forte population.

À 500 boids, les temps de frame de tous les modes se situent entre 14,139 ms et 15,128 ms. La simulation ne représente qu'une fraction faible de la frame, et les écarts de performance entre modes restent limités. À 30 000 boids, `SpatialParition`, `FlatGrid` et `FlatGridParallel` se situent entre 40,873 ms et 41,778 ms de frame. À partir de 40 000 boids, les temps GPU totaux dépassent largement les temps CPU des modes à grille et deviennent le facteur dominant du temps de frame.

Les mesures proviennent d'une seule exécution par cas. Les écarts inférieurs à environ 1 ms entre modes doivent être considérés comme du bruit de mesure. Le benchmark ne fournit pas d'intervalle de confiance ni de répétition intercalée des modes.

## Recommandations

1. Utiliser `Sequential` comme référence de validation et non comme mode de production au-delà de quelques milliers de boids. Son coût quadratique et sa mise à jour en place simplifient la compréhension, mais son temps CPU dépasse 100 ms à 10 000 boids sur la machine testée.

2. Préférer `ParallelFor` sur les boids lorsque la simulation doit rester proche du parcours complet et que la population reste modérée. Le mode `Parallel` obtient un facteur 7,20 à 10 000 boids avec une mise en oeuvre simple et sans allocation persistante de grille.

3. Écarter `ParallelFlat` pour cette charge. L'aplatissement de la boucle de paires ajoute des tableaux d'accumulateurs par tâche et une phase de fusion coûteuse. Le mode reste plus lent que `Parallel` à toutes les populations mesurées.

4. Utiliser une grille spatiale fondée sur un tableau trié par comptage dès que la population dépasse quelques milliers de boids. `FlatGridParallel` réduit le coût CPU d'un facteur 61,0 à 10 000 boids et conserve 21,605 ms à 100 000 boids. Cette structure supprime les allocations par cellule et améliore la localité mémoire par rapport aux listes dynamiques de `SpatialParition`.

5. Ne pas déduire le gain de temps de frame du seul temps de simulation. À 100 000 boids, `FlatGridParallel` utilise 21,605 ms de CPU mais la frame dure 104,679 ms à cause du rendu. Toute optimisation du calcul en dessous de ce plancher GPU n'améliore pas le temps de frame.

6. Réserver `GPUCompute` aux situations où le thread CPU est le facteur limitant et où le GPU dispose d'une marge. Sur la GTX 970 à 100 000 boids, le mode GPU ajoute 15,147 ms de calcul GPU à une frame déjà limitée par le rendu et réduit le temps de frame par rapport à `FlatGrid` et `FlatGridParallel`. À 10 000 boids, les temps de frame des modes avancés sont pratiquement identiques.

7. Mesurer systématiquement le temps CPU du chemin de simulation, le temps GPU de la simulation, le temps GPU de la frame et le temps de frame complet. Ces quatre indicateurs permettent de distinguer un gain de calcul d'un gain réel sur le temps de frame.

8. Conserver une architecture séparant la simulation, la configuration et le rendu. Le partage de `FBoidsGridConfig` entre CPU et GPU, la centralisation de la configuration dans `FBoidsRuntimeConfig`, l'usage d'instances de maillage et la réutilisation des tampons de grille limitent les divergences de comportement et les coûts d'allocation.

## Aller plus loin

1. Évaluer le framework Mass. Une implantation sous forme d'entités et de processeurs Mass permettrait de comparer l'approche tableau actuelle à une architecture orientée données du moteur, avec gestion de foule et traitement par lots.

2. Remplacer la grille uniforme par un octree ou une grille hiérarchique. La grille actuelle est bornée à 128 cellules par axe et devient moins efficace lorsque la distribution des boids est très hétérogène. Une structure adaptative réduirait le nombre de cellules vides dans les zones denses ou étendues.

3. Paralléliser la construction de la grille CPU. Dans `FlatGridParallel`, le comptage, la somme préfixe, la répartition et la copie triée restent séquentiels. Une somme préfixe parallèle et une répartition par blocs pourraient réduire la part séquentielle à forte population.

4. Profiler le rendu des instances. À 100 000 boids, le temps GPU total atteint 105,227 ms en `FlatGridParallel` et 118,696 ms en `GPUCompute`, alors que la simulation représente une part réduite de ce temps. Il faut analyser le coût du rendu des instances, de la mise à jour des transformations, des matériaux et des passes de post-traitement pour identifier le goulot réel.

5. Supprimer le readback complet des positions pour le rendu GPU. Le mode actuel récupère chaque frame les états des boids pour mettre à jour le composant d'instances. Une représentation directement consommée par le pipeline de rendu, par exemple des instances mises à jour sur GPU ou une étape de vertex dédiée, éviterait ce transfert et la reconstruction des transformations côté CPU.

6. Répéter les campagnes de mesure sur plusieurs exécutions, avec un ordre de modes aléarisé ou intercalé, et ajouter les intervalles de confiance. Tester également la sensibilité aux paramètres de voisinage, à la taille du monde, au nombre de coeurs et au modèle de carte graphique.

7. Valider la parité fonctionnelle entre CPU et GPU. Les deux chemins partagent les mêmes règles, mais les mises à jour en place de `Sequential` et de `SpatialParition` diffèrent des mises à jour différées des autres modes. Une comparaison de trajectoires sur des graines aléatoires fixées préciserait l'effet de ces différences.

## Références

[1] C. W. Reynolds, "Flocks, herds and schools: A distributed behavioral model", ACM SIGGRAPH Computer Graphics, vol. 21, no. 4, p. 25-34, juillet 1987.

[2] M. McCool, J. Reinders, and A. Robison, "Structured Parallel Programming: Patterns for Efficient Computation", San Francisco, CA, USA: Morgan Kaufmann, 2012.

[3] R. Nystrom, "Game Programming Patterns", Seattle, WA, USA: Genever Benning, 2014.

[4] B. Zhou and S. Zhou, "Parallel simulation of group behaviors", Proceedings of the 2004 Winter Simulation Conference, 2004.

[5] M. Marzolla and G. D'Angelo, "Parallel Sort-Based Matching for Data Distribution Management on Shared-Memory Multiprocessors", mars 2017.

[6] M. Marzolla, G. D'Angelo, and M. Mandrioli, "A Parallel Data Distribution Management Algorithm", Proceedings of International Symposium on Distributed Simulation and Real Time Applications, septembre 2013.

[7] D. P. B. Joselli, F. R. Z. Neto, C. R. Rodrigues, R. R. Tozour, and E. W. Clua, "A Flocking Boids Simulation and Optimization Structure for Mobile Multicore Architectures", Proceedings of SBGames 2012, 2012.

[8] U. Erra, R. De Chiara, V. Scarano, and M. Tatafiore, "Massive Simulation Using GPU of a Distributed Behavioral Model of a Flock with Obstacle Avoidance", Euro-Par 2004 Parallel Processing Workshops, p. 233-240, 2004.

[9] A. R. Silva, W. S. Lages, and L. Chaimowicz, "Improving Boids Algorithm in GPU Using Estimated Self Occlusion", Proceedings of SBGames 2008, 2008.

[10] V. Tomáš, "flocking.cpp: Implementation of Boids on CPU and GPU Using Compute Shaders", https://github.com/notlikely/flocking.cpp, 2020.
