tude comparative et empirique des mécanismes de 
parallélisme dans Unreal Engine appliqués à la simulation de 
systèmes émergents

$$
\int_0^1 x^2 \, dx = \frac{1}{3}
$$

Intro

Boids

## Journal
Lectures
09-16
revue de littérature
09-23
Je travaille sur la partie revue de littérature en indiquant pour chaque référence, dans ce qui sera éventuellement mon rapport final, quelle information elle apporte et comment ça peut être utilise au projet. Je documente aussi les approches non naïves possibles dans Unreal.
09-30
J'ai terminé et de setuper mon environnement de développement sur Unreal/Linux et j'ai créé mon projet que j'ai mis sur GitHub. Je suis prêt à commencer à coder.
10-07
architecture
boids
manager
10-14
premier version naive fonctionnelle
settings
setting modifiables au runtime
10-21
refactoring version naive
10-28
--
11-04
Frontiere similation
11-11
Naive Parralel for
Switch au runtime entre solution parallelle et solution sequentielle
11-18
experimentation avec les poids de l'algorithme boids
11-25
Solution paralleleFlat avec tableau au lieu de matrice
12-02
Partition spatial naive
12-09
retirer le calcul des collisions sur les boids
partition spatiale comptée
version GPU
Redaction rapport
retrait gu engine mod pour stat : pas besoin de mesure en us ou ns
12-16
captures ici

Versions algo
- Naif
- ParallelFor
- ParallelForFlat
- SpatialPartition
- SpatialPartitionFlat
- SpatialPartitionFlatParallel
- GPU

Finding

Recommendations

Aller plus loin
Mass framework
Octree
Sur ce projet les meilleures implémentation de l'algorithme des Boids sont maintenant GPU bound, ce qui veut dire que c'est le GPU aui consitue le goulot d'étranglement pour le framerate total. Le problème se situe probablement au niveau du renderer dont il faudrait analyser les performance pour comprendre comment en améliorer les performances.


La simulation de comportements collectifs (ex. volées d'oiseaux, bancs de 
poissons), fréquemment basée sur l'algorithme des Boids de Craig Reynolds, repose 
sur des interactions locales dont la complexité algorithmique est typiquement 
quadratique. Lorsqu'elle est implémentée de manière séquentielle ou naïve au sein 
d'un moteur de jeu moderne comme Unreal Engine, cette simulation devient 
rapidement un goulot d'étranglement pour le processeur à mesure que le nombre 
d'agents augmente. Bien qu'Unreal Engine intègre diverses architectures de 
parallélisme (Task Graph, ParallelFor, MassFramework), le choix et l'efficacité 
relative de ces mécanismes pour ce type de charge de calcul restent peu 
documentés de façon comparative.
L'objectif principal de cette étude est d'évaluer de manière empirique l'impact des 
différents paradigmes de parallélisme d'Unreal Engine sur les performances d'une 
simulation d'agents autonomes.
Cet objectif principal est divisé comme suit:
• Identifier et catégoriser les mécanismes de parallélisme natifs d'Unreal 
Engine applicables aux simulations d'agents.
Page 4 de 5
• Développer un prototype de référence sous forme d’implémentation naïve 
séquentielle qui servira de point de comparaison.
• Implémenter les variantes parallèles de l'algorithme des Boids en exploitant 
les architectures identifiées.
• Mesurer quantitativement le gain de performance apporté par chaque 
approche selon plusieurs échelles de charge.
• Formuler un guide de recommandations sur les meilleures pratiques de 
parallélisation dans Unreal Engine.
Le projet adoptera une démarche expérimentale découpée en trois phases :
1. Revue de la littérature : Analyse de la documentation technique et travaux 
existants afin de recenser les fonctionnalités de multithreading compatibles 
avec le système de boids dans le moteur de jeu Unreal Engine.
2. Implémentation et expérimentation : Programmation de la version 
séquentielle de l'algorithme, puis décomposition et portage du code sur les 
différents systèmes parallèles retenus.
3. Analyse comparative : Profilage des performances (temps de calcul par image 
en millisecondes, charge CPU/GPU) en faisant varier le nombre d'entités.
Les résultats permettront de dresser un profil de performance des outils de 
parallélisme d'Unreal Engine face à un problème algorithmique lourd. L'étude se 
conclura par des recommandations d'ingénierie logicielle destinées à guider le choix 
des architectures parallèles selon les contraintes de simulation


[1] C. W. Reynolds, “Flocks, herds and schools: A distributed behavioral model”, 
ACM SIGGRAPH Computer Graphics, vol. 21, no. 4, pp. 25–34, Jul. 1987.
[2] M. McCool, J. Reinders, and A. Robison, “Structured Parallel Programming: 
Patterns for Efficient Computation”, San Francisco, CA, USA: Morgan Kaufmann, 
2012.
[3] R. Nystrom, “Game Programming Patterns”, Seattle, WA, USA: Genever Benning, 
2014.
[4] B. Zhou and S. Zhou, “Parallel simulation of group behaviors”, Proceedings of the 
2004 Winter Simulation Conference, 2004.
[5] M. Marzolla and G. D'Angelo, “Parallel Sort-Based Matching for Data Distribution 
Management on Shared-Memory Multiprocessors”, Mar. 2017.
[6] M. Marzolla, G. D'Angelo, and M. Mandrioli, “A Parallel Data Distribution 
Management Algorithm”, Proceedings of International Symposium on Distributed 
Simulation and Real Time Applications, Sep. 2013.
Page 5 de 5
[7] D. P. B. Joselli, F. R. Z. Neto, C. R. Rodrigues, R. R. Tozour, and E. W. Clua, “A 
Flocking Boids Simulation and Optimization Structure for Mobile Multicore 
Architectures”, Proceedings of SBGames 2012, 2012.
[8] U. Erra, R. De Chiara, V. Scarano, and M. Tatafiore, “Massive Simulation Using 
GPU of a Distributed Behavioral Model of a Flock with Obstacle Avoidance”, Euro-Par 
2004 Parallel Processing Workshops, pp. 233–240, 2004.
[9] A. R. Silva, W. S. Lages, and L. Chaimowicz, “Improving Boids Algorithm in GPU 
Using Estimated Self Occlusion”, Proceedings of SBGames 2008, 2008.
[10] V. Tomáš, “flocking.cpp: Implementation of Boids on CPU and GPU Using 
Compute Shaders”, https://github.com/notlikely/flocking.cpp , 2020.
