# Projet 10 — Gestion d'une pharmacie de quartier

## Description
Application console en langage C pour gérer les médicaments, les lots, les stocks,
les approvisionnements, les ventes, les fournisseurs, les alertes et l'historique.

## Compilation
Avec GCC :
```bash
gcc -std=c11 -Wall -Wextra -o pharmacie main.c
```

## Exécution
Linux/macOS :
```bash
./pharmacie
```
Windows :
```bash
pharmacie.exe
```

## Fonctionnalités
1. Gestion des médicaments : ajout, affichage, recherche, modification et suppression.
2. Gestion des lots et des stocks.
3. Approvisionnement : création d'une entrée de stock.
4. Vente : contrôle de stock et prélèvement prioritaire dans le lot dont la date de péremption est la plus proche (FEFO).
5. Alertes : lots expirés/proches de l'expiration et stock faible.
6. Historique des mouvements.
7. Gestion des fournisseurs (module complémentaire).
8. Statistiques du stock (module complémentaire).

## Structures de données avancées
- Liste chaînée : médicaments, lots et fournisseurs. Elle permet d'ajouter dynamiquement des éléments.
- File FIFO : les approvisionnements sont placés dans une file puis traités dans l'ordre d'arrivée.

## Persistance
- `medicaments.txt` : fiches des médicaments.
- `lots.txt` : lots, quantités et dates de péremption.
- `fournisseurs.txt` : fournisseurs.
- `mouvements.txt` : historique append-only des entrées et sorties.

Les fichiers de données sont créés automatiquement dans le répertoire d'exécution.
Une sauvegarde est effectuée à la sortie ou via le menu.

## Remarque pédagogique
Ce projet est une base pédagogique. Pour un usage réel en pharmacie, il faudrait renforcer
la validation calendaire des dates, la traçabilité des fournisseurs et factures, les règles
réglementaires, les sauvegardes transactionnelles et les contrôles d'accès.