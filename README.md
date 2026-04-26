# Système Distribué sur ESP32 — Détection & Prévention d'Interblocage

![Platform](https://img.shields.io/badge/platform-ESP32%20%2F%20ESP32--S3-blue)
![Language](https://img.shields.io/badge/language-C%2B%2B%20%28Arduino%29-orange)
![Protocol](https://img.shields.io/badge/protocol-ESP--NOW-green)
![Course](https://img.shields.io/badge/cours-Systèmes%20Distribués-purple)

> Démonstration physique de l'exclusion mutuelle distribuée sur trois microcontrôleurs ESP32, avec détection de cycles par DFS, résolution par préemption, et horloge vectorielle de Fidge/Mattern — sans mémoire partagée ni infrastructure Wi-Fi.

---

## Table des matières

1. [Vue d'ensemble du projet](#1-vue-densemble-du-projet)
2. [Matériel utilisé](#2-matériel-utilisé)
3. [Fondements théoriques](#3-fondements-théoriques)
   - 3.1 [L'exclusion mutuelle dans les systèmes distribués](#31-lexclusion-mutuelle-dans-les-systèmes-distribués)
   - 3.2 [États d'un processus](#32-états-dun-processus)
   - 3.3 [L'algorithme centralisé](#33-lalgorithme-centralisé)
   - 3.4 [L'interblocage — Conditions de Coffman](#34-linterblocage--conditions-de-coffman)
   - 3.5 [Détection d'interblocage — Graphe d'Attente](#35-détection-dinterblocage--graphe-dattente)
   - 3.6 [Horloge vectorielle de Fidge/Mattern](#36-horloge-vectorielle-de-fidgemattern)
   - 3.7 [Prévention — Ordonnancement des ressources](#37-prévention--ordonnancement-des-ressources)
4. [Architecture matérielle](#4-architecture-matérielle)
5. [Architecture logicielle](#5-architecture-logicielle)
   - 5.1 [Protocole de communication](#51-protocole-de-communication)
   - 5.2 [Structure des fichiers](#52-structure-des-fichiers)
   - 5.3 [Nœud 1 — Coordinateur](#53-nœud-1--coordinateur)
   - 5.4 [Nœuds 2 & 3 — Travailleurs](#54-nœuds-2--3--travailleurs)
   - 5.5 [Thread safety — Dual-core ESP32-S3](#55-thread-safety--dual-core-esp32-s3)
6. [Scénarios automatiques](#6-scénarios-automatiques)
7. [Affichage TFT — Nœud 1](#7-affichage-tft--nœud-1)
8. [Mode de fonctionnement](#8-mode-de-fonctionnement)
9. [Problèmes techniques rencontrés et solutions](#9-problèmes-techniques-rencontrés-et-solutions)
10. [Flash & Installation](#10-flash--installation)
11. [Contributeurs](#11-contributeurs)

---

## 1. Vue d'ensemble du projet

Ce projet est une **démonstration physique** de l'exclusion mutuelle dans un système distribué, implémentée sur trois microcontrôleurs ESP32 qui communiquent exclusivement par échange de messages via **ESP-NOW** (IEEE 802.11 Action Frames).

Le système illustre de façon concrète et visuelle les concepts fondamentaux du cours :

| Concept | Implémentation |
|---|---|
| Exclusion mutuelle | Un seul processus en section critique à la fois |
| Algorithme centralisé | Nœud 1 = coordinateur avec vue globale |
| Interblocage | Attente circulaire entre 3 processus |
| Détection | Graphe d'Attente + DFS |
| Résolution | Préemption du processus victime |
| Prévention | Ordonnancement des ressources (Coffman) |
| Horloge logique | Horloge vectorielle de Fidge/Mattern |

**Contraintes du système distribué respectées :**
- Aucune mémoire partagée entre les nœuds
- Aucune horloge physique globale
- Toute coordination passe uniquement par l'échange de messages

---

## 2. Matériel utilisé

### Nœud 1 — Coordinateur + Processus P1

| Composant | Détail |
|---|---|
| Microcontrôleur | ESP32-S3 (ES3C28P) — dual-core Xtensa LX7 @ 240 MHz |
| Écran | TFT IPS 2.8" 320×240 px, paysage, SPI (bibliothèque TFT_eSPI) |
| Tactile | FT6336 capacitif I²C — SCL=15, SDA=16, INT=17, RST=18 |
| LED | WS2812B adressable — GPIO **42** |
| Bouton | Boot — GPIO 0 |

### Nœuds 2 & 3 — Processus travailleurs

| Broche | Fonction |
|---|---|
| GPIO 23 | Bouton REQ R1 |
| GPIO 22 | Bouton REQ R2 |
| GPIO 21 | Bouton REQ R3 |
| GPIO 0 | Bouton BOOT — court = libérer, long (≥1s) = mode AUTO |
| GPIO 13 | LED — état de la ressource propre du nœud |

> **Important :** Changer `#define MY_ID` avant de flasher : `2` pour Nœud 2, `3` pour Nœud 3.

### Transport réseau

**ESP-NOW** — protocole Wi-Fi à faible latence d'Espressif basé sur des Action Frames IEEE 802.11. Pas besoin de routeur, pas d'infrastructure Wi-Fi. Communication broadcast vers `FF:FF:FF:FF:FF:FF` — chaque message envoyé par un nœud est reçu simultanément par les deux autres.

**Trame de message : 15 octets (packed)**

```
+----------+------------+------------------------+-------------+
| type (1) | emetteur(1)|  VC[P1,P2,P3] (12)    | ressource(1)|
+----------+------------+------------------------+-------------+
```

---

## 3. Fondements théoriques

### 3.1 L'exclusion mutuelle dans les systèmes distribués

Dans un système distribué, plusieurs processus s'exécutent en parallèle sur des machines distinctes et partagent des **ressources critiques** (fichiers, périphériques, zones mémoire...). L'exclusion mutuelle garantit qu'une ressource ne peut être utilisée que par **un seul processus à la fois**.

Contrairement aux systèmes centralisés, il n'existe :
- ni mémoire partagée
- ni horloge physique commune
- ni primitives de synchronisation classiques (mutex, sémaphores)

Toute coordination repose **uniquement sur l'échange de messages**.

**Propriétés fondamentales à garantir :**

| Propriété | Définition |
|---|---|
| **Sûreté** (Safety) | Au plus un processus en section critique à la fois. Deux processus ne peuvent jamais être simultanément DEDANS. |
| **Vivacité** (Liveness) | Tout processus DEMANDEUR finit par entrer en section critique en temps fini. Aucune famine. |

---

### 3.2 États d'un processus

Chaque processus peut se trouver dans l'un de ces trois états vis-à-vis d'une ressource :

```
                Demande d'accès              Autorisation accordée
                (MSG_REQUETE)                (MSG_SECTION)
   ┌──────────┐ ─────────────────────► ┌────────────┐ ──────────► ┌──────────┐
   │  DEHORS  │                        │ DEMANDEUR  │             │  DEDANS  │
   └──────────┘ ◄──────────────────────└────────────┘             └──────────┘
        ▲                    Libération (MSG_LIBERATION)                 │
        └────────────────────────────────────────────────────────────────┘
```

| État | Signification | LED Nœud 1 |
|---|---|---|
| **DEHORS** | Pas en SC, pas de demande | 🔵 Bleu |
| **DEMANDEUR** | Requête émise, attend autorisation | 🟠 Orange |
| **DEDANS** | Dans la section critique | 🟢 Vert |
| **Interblocage** | Attente circulaire détectée | 🔴 Rouge clignotant |

---

### 3.3 L'algorithme centralisé

**Méthode implémentée : Algorithme Centralisé**

Le **Nœud 1** joue le rôle de coordinateur. Il maintient la vue globale du système via deux tableaux :

```
detenteurs[Ri] = Pj   →  la ressource Ri est détenue par le processus Pj (0 = libre)
enAttente[Pi]  = Rj   →  le processus Pi attend la ressource Rj (0 = pas en attente)
```

**Fonctionnement :**

1. Un processus Pi veut accéder à Rj
   - Si Rj est **libre** → Pi entre directement en SC (`DEHORS → DEDANS`, diffuse `MSG_SECTION`)
   - Si Rj est **occupée** → Pi devient DEMANDEUR (`DEHORS → DEMANDEUR`, diffuse `MSG_REQUETE`)

2. Quand Pj libère Rj (`DEDANS → DEHORS`, diffuse `MSG_LIBERATION`) :
   - Le coordinateur voit la libération
   - Si Pi attendait Rj → auto-acquisition : Pi entre en SC

3. Le coordinateur peut **préempter** un processus en cas d'interblocage : il diffuse `MSG_PREEMPTION(victime)`, forçant la victime à libérer toutes ses ressources.

**Avantages :** Simple, facile à comprendre, garantit la sûreté.  
**Inconvénient :** Point unique de défaillance (si le coordinateur tombe, tout s'arrête).

---

### 3.4 L'interblocage — Conditions de Coffman

Un interblocage (deadlock) est une situation où un ensemble de processus se bloquent mutuellement, chacun attendant une ressource détenue par un autre.

**Les 4 conditions nécessaires (Coffman, 1971) :** toutes doivent être vraies simultanément.

| # | Condition | Description |
|---|---|---|
| 1 | **Exclusion mutuelle** | Chaque ressource est utilisée par au plus un processus |
| 2 | **Attente avec ressource** | Un processus peut attendre une ressource tout en tenant une autre |
| 3 | **Pas de préemption** | Une ressource ne peut être retirée de force à un processus |
| 4 | **Attente circulaire** | Il existe un cycle P1→P2→...→Pn→P1 où chaque Pi attend une ressource tenue par Pi+1 |

**Exemple — Scénario 1 (cycle à 3) :**

```
P1 tient R1, attend R2
P2 tient R2, attend R3      →  Cycle : P1 → P2 → P3 → P1
P3 tient R3, attend R1
```

---

### 3.5 Détection d'interblocage — Graphe d'Attente

Le coordinateur (Nœud 1) construit dynamiquement le **Graphe d'Attente (GA)** à partir du Graphe d'Allocation des Ressources (GAR).

**Construction du GA :**

```
Arc GAR Pi → Rj  (requête)   +  Arc GAR Rj → Pk  (affectation)
    ↓
Arc GA  Pi → Pk   (Pi attend une ressource tenue par Pk)
```

> Un arc `Pi → Pj` existe dans le GA si et seulement si Pi attend une ressource actuellement détenue par Pj.

**Détection du cycle — DFS :**

```c
bool detecterInterblocage() {
    int ga[4] = {0, 0, 0, 0};
    for (int i = 1; i <= 3; i++)
        if (enAttente[i] != 0) {
            int j = detenteurs[enAttente[i]];
            if (j != 0 && j != i) ga[i] = j;
        }
    for (int origine = 1; origine <= 3; origine++) {
        bool visite[4] = {};
        int cur = origine;
        while (cur != 0 && !visite[cur]) {
            visite[cur] = true;
            cur = ga[cur];
        }
        if (cur == origine) return true;  // cycle détecté !
    }
    return false;
}
```

Un **arc retour** vers le nœud d'origine = attente circulaire = interblocage.

**Résolution par préemption :** le coordinateur envoie `MSG_PREEMPTION(victime)`. La victime libère toutes ses ressources, brisant le cycle.

---

### 3.6 Horloge vectorielle de Fidge/Mattern

**Pourquoi pas l'horloge de Lamport ?**

L'horloge de Lamport (scalaire) garantit : si `a → b` alors `H(a) < H(b)`. Mais la réciproque est fausse : `H(a) < H(b)` ne signifie pas nécessairement `a → b`. Il est impossible de distinguer la causalité de la concurrence.

**L'horloge vectorielle (Fidge, 1988 / Mattern, 1988)** résout ce problème.

**Structure :** Chaque nœud `i` maintient un vecteur `VC[N]` :

```
VC = [H_P1, H_P2, H_P3]
```

**Règles :**

| Événement | Règle |
|---|---|
| **Envoi** d'un message par Pi | `VC[i]++` puis inclure VC complet dans le message |
| **Réception** d'un message par Pi | `VC[k] = max(VC[k], msg.VC[k])` pour tout k, puis `VC[i]++` |
| **Événement interne** de Pi | `VC[i]++` |

**Propriété fondamentale :**

```
a → b  ⟺  VC(a) ≤ VC(b)  (≤ composante par composante, avec au moins une <)
a ∥ b  ⟺  VC(a) ≮ VC(b)  ET  VC(b) ≮ VC(a)
```

**Exemple dans notre système :**

```
Nœud 1 envoie MSG_REQUETE(R2) :    VC = [1, 0, 0]
Nœud 2 reçoit et répond :          VC = [1, 1, 0]
Nœud 3 reçoit le message de N2 :   VC = [1, 1, 1]  →  causalité complète tracée
```

**Implémentation (`Protocol.h`) :**

```c
inline void tickVC(uint8_t localIdx) {
    vcLocal[localIdx]++;
}

inline void syncVC(const uint32_t recv[VC_SIZE], uint8_t localIdx) {
    for (int i = 0; i < VC_SIZE; i++)
        if (recv[i] > vcLocal[i]) vcLocal[i] = recv[i];
    vcLocal[localIdx]++;
}
```

---

### 3.7 Prévention — Ordonnancement des ressources

**Méthode : Ordonnancement des ressources (Resource Ordering)**

Cette méthode brise la **condition 4 de Coffman** (attente circulaire) en imposant un ordre total sur les ressources.

**Règle :**
> Un processus Pi peut demander la ressource Rj **uniquement si** `Rj > max{Rk | Pi détient Rk}`.

**Pourquoi cela élimine les cycles ?**

Supposons un cycle P1 → P2 → ... → Pn → P1 :
- P1 tient R_a et attend R_b → R_b > R_a
- P2 tient R_b et attend R_c → R_c > R_b
- ...
- Pn tient R_z et attend R_a → R_a > R_z

Ce qui implique R_b > R_a > R_z > ... > R_b — **contradiction**. Aucun cycle ne peut exister.

**Application dans les 3 scénarios :**

| Scénario | Sans prévention | Avec prévention |
|---|---|---|
| S1 : P3 tient R3, demande R1 | Deadlock | 1 < 3 → **BLOQUÉ** |
| S2 : P2 tient R2, demande R1 | Deadlock | 1 < 2 → **BLOQUÉ** |
| S3 : P3 tient R3, demande R1 | Deadlock | 1 < 3 → **BLOQUÉ** |

**Toggle en temps réel :** le bouton PREV sur l'écran de N1 bascule la prévention et diffuse `MSG_PREVENTION` à N2/N3.

---

## 4. Architecture matérielle

```
┌─────────────────────────────────────────────────────────────────┐
│                    MAILLAGE ESP-NOW (broadcast)                 │
│                     FF:FF:FF:FF:FF:FF                           │
│                                                                 │
│   ┌─────────────────────┐         ┌──────────────────────────┐  │
│   │   NŒUD 1            │◄───────►│   NŒUD 2                 │  │
│   │   ESP32-S3          │         │   ESP32 DevKit           │  │
│   │   Coordinateur+P1   │         │   Processus P2 (R2)      │  │
│   │                     │         │   Boutons: REQ R1/R2/R3  │  │
│   │  [TFT 320×240]      │         │   LED GPIO 13            │  │
│   │  [Touch FT6336]     │         └──────────────────────────┘  │
│   │  [LED WS2812B 42]   │                    │                  │
│   │  [Boot GPIO 0]      │◄───────────────────►                  │
│   └─────────────────────┘         ┌──────────────────────────┐  │
│             │                     │   NŒUD 3                 │  │
│             └────────────────────►│   ESP32 DevKit           │  │
│                                   │   Processus P3 (R3)      │  │
│                                   │   Boutons: REQ R1/R2/R3  │  │
│                                   │   LED GPIO 13            │  │
│                                   └──────────────────────────┘  │
└─────────────────────────────────────────────────────────────────┘
```

---

## 5. Architecture logicielle

### 5.1 Protocole de communication

**6 types de messages, 15 octets chacun :**

| Message | Valeur | Direction | Signification |
|---|---|---|---|
| `MSG_REQUETE` | 1 | Pi → tous | Pi demande Rj (occupée) → DEHORS → DEMANDEUR |
| `MSG_SECTION` | 2 | Pi → tous | Pi entre en SC → DEMANDEUR → DEDANS |
| `MSG_LIBERATION` | 3 | Pi → tous | Pi libère Rj → DEDANS → DEHORS |
| `MSG_PREEMPTION` | 4 | N1 → tous | N1 force un processus hors de la SC |
| `MSG_SCENARIO` | 5 | N1 → N2/N3 | Numéro du prochain scénario AUTO |
| `MSG_PREVENTION` | 6 | N1 → tous | Activer (1) / désactiver (0) la prévention |

**Cas spéciaux de `MSG_PREEMPTION` selon `ressourceID` :**

| ressourceID | Signification |
|---|---|
| 1, 2 ou 3 | Préempter le processus P(ressourceID) |
| 0 | Reset global : tous les nœuds retournent à l'état initial du scénario |
| 0xFF | Stop AUTO : tous les nœuds retournent en mode MANUEL, état DEHORS |

---

### 5.2 Structure des fichiers

```
.
├── Protocol.h                     ← Partagé par les 3 nœuds
│     ├── Horloge vectorielle (tickVC, syncVC)
│     ├── Types de messages (TypeMessage, Message)
│     └── Table des scénarios (CIBLE_AUTO[3][4])
│
├── inter_project_n1/
│     ├── inter_project_n1.ino     ← Nœud 1 uniquement
│     └── touch.h
│
└── inter_project_n2and3/
      └── inter_project_n2and3.ino ← Nœuds 2 et 3 (MY_ID = 2 ou 3)
```

---

### 5.3 Nœud 1 — Coordinateur

**Double rôle :**
1. **Processus P1** — détient initialement R1, peut demander R2 ou R3
2. **Coordinateur** — seul nœud avec vue globale complète de `detenteurs[]` et `enAttente[]`

**Machine d'états AUTO (7 états) :**

```
          Boot
            │
            ▼
         IDLE ──────────────────────────────────────────────────────┐
            │                                                        │
            ▼                                                        │
       RESETTING ──► (3× MSG_PREEMPTION(0) + MSG_PREVENTION + MSG_SECTION(R1) + MSG_SCENARIO)
            │ 3 envois OK
            ▼
       STABILIZE ──► Attendre confirmation N2 et N3 (detenteurs[2]==2 ET detenteurs[3]==3)
            │ N2/N3 confirmés                        │ timeout + retry
            ▼                                        └──► RESETTING
       REQUESTING ──► P1 demande sa cible, attendre interblocage
            │ interblocage détecté   │ timeout (9s)
            │                        └──► retry ou ECHEC
            ▼
       DEADLOCKED ──► Pause 1.5s (affichage)
            │
            ▼
       RESOLVING ──► Préempter un processus du cycle
            │ interblocage résolu    │ timeout (4s) → retry autre victime
            ▼
         DONE ──► Afficher résultat 2.5s, puis scénario suivant (S1→S2→S3→S1)
            │
            └──────────────────────────────────────────────────────►┘
```

**États de la LED WS2812B (GPIO 42) :**

| Couleur | État de P1 |
|---|---|
| 🔵 Bleu fixe | DEHORS |
| 🟠 Orange fixe | DEMANDEUR |
| 🟢 Vert fixe | DEDANS |
| 🔴 Rouge clignotant | Interblocage détecté |

---

### 5.4 Nœuds 2 & 3 — Travailleurs

**Tableau `jeDetiens[]` — vue locale fiable :**

Le problème : `detenteurs[]` est une vue globale mise à jour par les messages de **tous** les nœuds. Si N3 auto-acquiert R1 puis reçoit `MSG_SECTION(R1)` de P1, `detenteurs[1]` est écrasé par `1` et `libererTout()` ne trouve rien à libérer.

La solution : `jeDetiens[r] = true` si et seulement si **ce nœud a envoyé `MSG_SECTION(r)` sans encore envoyer `MSG_LIBERATION(r)`**. Ce flag est entièrement local et immunisé contre les écrasements.

```c
void libererTout() {
    for (int r=1;r<=3;r++) if(jeDetiens[r]){
        jeDetiens[r]=false; detenteurs[r]=0; lib[r]=1;
    }
    // Annuler aussi une requête pendante si DEMANDEUR
    if (pending != 0 && !lib[pending])
        diffuser(MSG_LIBERATION, pending);
}
```

**LED GPIO 13 — état de la ressource propre du nœud :**

| État LED | Signification |
|---|---|
| ● Allumée fixe | Ressource AFFECTÉE |
| ◉ Clignotement | Ressource CONVOITÉE (quelqu'un attend) |
| ○ Éteinte | Ressource LIBRE |

---

### 5.5 Thread safety — Dual-core ESP32-S3

Le callback ESP-NOW s'exécute sur **Core 0** (tâche WiFi), tandis que `loop()` s'exécute sur **Core 1** (tâche Arduino).

**Problème spécifique : `volatile` ne suffit pas**

Sur Xtensa LX7, `volatile` empêche seulement le *compilateur* de mettre en cache une variable. Il n'émet **pas** de barrière mémoire CPU (`MEMW`). Core 1 peut lire une valeur obsolète même si Core 0 a écrit la nouvelle valeur.

**Solution : spinlock FreeRTOS**

```c
static portMUX_TYPE gMux = portMUX_INITIALIZER_UNLOCKED;

// Dans loop() (Core 1)
portENTER_CRITICAL(&gMux);
bool v = interblocage;
portEXIT_CRITICAL(&gMux);

// Dans le callback (Core 0)
portENTER_CRITICAL_ISR(&gMux);
interblocage = detecterInterblocage();
portEXIT_CRITICAL_ISR(&gMux);
```

**Règles strictes dans le callback (Core 0, stack ~4 KB) :**

| Interdit ✗ | Raison |
|---|---|
| Appeler TFT (SPI lourd) | Stack overflow |
| Appeler `esp_now_send()` | Envoi ré-entrant non supporté sur S3 |
| Appeler NeoPixel / I²C | Instable en contexte WiFi |
| `va_list` lourd (`printf`) | Stack overflow |

**Pattern dirty flag + FIFO :**

```
Callback (Core 0)            loop() (Core 1)
      │                            │
      ├─ Mettre à jour l'état       ├─ Vider FIFO → diffuser()
      ├─ enfileDiff(MSG_SECTION)    ├─ if (ledDirty)   majLED()
      ├─ ledDirty = true            ├─ if (ecranDirty) majEcran()
      └─ ecranDirty = true          └─ gererTactile()
```

FIFO 8 slots — élimine les messages perdus quand plusieurs événements arrivent rapidement.

---

## 6. Scénarios automatiques

Trois scénarios d'interblocage distincts sont joués en boucle infinie en mode AUTO.

| Scénario | P1 demande | P2 demande | P3 demande | Cycle formé |
|---|---|---|---|---|
| **S1** | R2 (tenu par P2) | R3 (tenu par P3) | R1 (tenu par P1) | P1 → P2 → P3 → P1 |
| **S2** | R2 (tenu par P2) | R1 (tenu par P1) | — (reste DEDANS R3) | P1 → P2 → P1 |
| **S3** | R3 (tenu par P3) | — (reste DEDANS R2) | R1 (tenu par P1) | P1 → P3 → P1 |

**Chronologie d'un scénario complet (exemple S1) :**

```
t=0s    Reset global. P1 tient R1, P2 tient R2, P3 tient R3.
t=0.6s  N2 et N3 confirment leur état via MSG_SECTION.
t=1s    STABILIZE → tous confirmés → REQUESTING.
t=3s    P1 demande R2 (DEHORS → DEMANDEUR).
t=5.5s  P2 demande R3 (DEHORS → DEMANDEUR).
t=7s    P3 demande R1 (DEHORS → DEMANDEUR).
t=7s    N1 détecte le cycle P1→P2→P3→P1 → DEADLOCKED.
t=8.5s  Préemption de P2 → P2 libère R2 → P1 acquiert R2 → cycle brisé.
t=11s   Affichage du résultat → passage à S2.
```

**Avec prévention active :**

```
S1 : P3 tient R3, veut R1 → 1 < 3 → BLOQUÉ → cycle impossible
S2 : P2 tient R2, veut R1 → 1 < 2 → BLOQUÉ → cycle impossible
S3 : P3 tient R3, veut R1 → 1 < 3 → BLOQUÉ → cycle impossible
```

---

## 7. Affichage TFT — Nœud 1

```
┌──────────────────────────────────────────────────────────────┐
│  MODE MANUEL — EXCLUSION MUTUELLE           [VC: 4, 2, 3]    │
├──────────────────────────┬───────────────────────────────────┤
│   Pi          Ri         │  PROC  ÉTAT       SC    ATT       │
│                          │────────────────────────────────── │
│  ┌P1┐       ┌R1┐         │  P1   DEDANS      R1    —         │
│      ──────►             │  P2   DEMANDEUR   R2    R3        │
│  ┌P2┐  ◄── ┌R2┐          │  P3   DEHORS      —     —         │
│      ──────►             │────────────────────────────────── │
│  ┌P3┐       ┌R3┐         │  Propriétés :                     │
│                          │  Sûreté    OK                     │
│                          │  Vivacité  OK                     │
│                          │ ┌─────────────────────────────┐   │
│                          │ │ PREV: INACTIF  [TAP]        │   │
│                          │ └─────────────────────────────┘   │
├──────────────────────────┴───────────────────────────────────┤
│  [4] P2 DEMANDEUR R3                                         │
│  [3] P1 DEDANS SC(R1)                                        │
│  [2] N1 prêt                                                 │
├──────────────┬──────────────┬──────────────┬─────────────────┤
│   REQ R1     │   REQ R2     │   REQ R3     │   LIBÉRER       │
└──────────────┴──────────────┴──────────────┴─────────────────┘
```

- **Pane gauche (GAR) :** Cercles = processus, carrés = ressources. Flèche jaune = affectation. Flèche rouge = requête. Contour rouge = processus dans le cycle.
- **Pane droite :** Tableau d'états en temps réel + badge PREV tap-able.
- **En-tête :** Rouge avec "INTERBLOCAGE — ATTENTE CIRCULAIRE" quand un cycle est détecté.
- **Journal :** 3 derniers événements avec horodatage vectoriel `[VC_P1]`.

---

## 8. Mode de fonctionnement

### Mode MANUEL

| Action | Nœud 1 (écran tactile) | Nœuds 2 & 3 (boutons) |
|---|---|---|
| Demander Rj | Toucher "REQ Rj" | Appuyer sur le bouton GPIO correspondant |
| Libérer tout | Toucher "LIBÉRER" | Appui court sur Boot (GPIO 0) |
| Activer AUTO | Boot (GPIO 0) | Appui long Boot (≥1s) |
| Toggle PREV | Toucher le badge PREV | — |

### Mode AUTO

Activé par Boot sur N1. N2 et N3 entrent automatiquement en AUTO dès qu'ils reçoivent le signal de reset de N1.

**Pour revenir en MANUEL :** appuyer sur Boot (N1) à tout moment. Tous les nœuds reviennent en DEHORS simultanément.

---

## 9. Problèmes techniques rencontrés et solutions

### 9.1 Crash ESP32-S3 dans le callback ESP-NOW

**Problème :** Le callback appelait `majEcran()` (dessin TFT SPI lourd) et `esp_now_send()`. Stack overflow immédiat sur Core 0.

**Solution :** Pattern dirty flag. Le callback ne fait que mettre à jour les variables d'état et lever des flags. `loop()` fait le dessin et les envois en sécurité.

### 9.2 `volatile` insuffisant sur Xtensa LX7

**Problème :** `interblocage` était `volatile bool`. Core 1 lisait indéfiniment `false` même après que Core 0 l'ait mis à `true`. La machine d'états ne voyait jamais le deadlock.

**Solution :** `lireInterblocage()` — enveloppe la lecture dans `portENTER_CRITICAL` qui émet un `MEMW` (Memory Write barrier).

### 9.3 Réinitialisation répétée effaçant les confirmations N2/N3

**Problème :** `reinitialiserLocal()` était appelé 3 fois (une par broadcast reset), effaçant `detenteurs[2]` et `detenteurs[3]` juste au moment où N2/N3 envoyaient leurs confirmations.

**Solution :** `reinitialiserLocal()` appelé **une seule fois** au début de la phase RESETTING (`if (resetEnvois == 0)`).

### 9.4 Race condition MSG_PREEMPTION(0) / MSG_SCENARIO

**Problème :** Chaque appel à `broadcastReset()` envoyait les deux messages. Le 2ème et 3ème broadcast faisaient re-déclencher l'auto, annulant le premier.

**Solution :** Séparation en deux fonctions — `broadcastResetOnly()` (3 fois) puis `broadcastScenario()` (une seule fois).

### 9.5 Ressource bloquée après libération manuelle

**Problème :** `libererTout()` cherchait `detenteurs[r]==MY_ID`. Si N3 avait auto-acquis R1 puis reçu `MSG_SECTION(R1)` de P1, `detenteurs[1]` était écrasé par `1` et R1 n'était jamais libérée.

**Solution :** Tableau `jeDetiens[]` — vue locale immunisée contre les écrasements.

### 9.6 Boot race au démarrage

**Problème :** N1 envoyait `MSG_SECTION(R1)` immédiatement après `esp_now_init()`. N2/N3 manquaient le message et considéraient R1 comme libre.

**Solution :** 3 envois avec délai de 30ms au démarrage. De plus, quand N1 reçoit l'annonce de boot d'un nœud, il re-diffuse automatiquement l'état de toutes ses ressources.

---

## 10. Flash & Installation

### Dépendances Arduino (Library Manager)

| Bibliothèque | Utilisée par |
|---|---|
| `TFT_eSPI` | Nœud 1 — affichage |
| `Adafruit NeoPixel` | Nœud 1 — LED WS2812B |
| `FT6336` (ou compatible) | Nœud 1 — tactile |

### Flasher Nœud 1

1. Ouvrir `inter_project_n1/inter_project_n1.ino` dans l'IDE Arduino
2. Board : **ESP32S3 Dev Module** — Partition Scheme : **Default 4MB**
3. Copier `Protocol.h` et `touch.h` dans le même dossier
4. Flasher

### Flasher Nœuds 2 & 3

1. Ouvrir `inter_project_n2and3/inter_project_n2and3.ino`
2. Éditer `#define MY_ID` : `2` pour Nœud 2, `3` pour Nœud 3
3. Board : **ESP32 Dev Module**
4. Flasher chaque nœud séparément

> Les trois nœuds doivent être sur le **même canal Wi-Fi** (canal 0 par défaut dans le code). Aucune configuration réseau supplémentaire n'est nécessaire.

---

## 11. Contributeurs

| Nom | Rôle |
|---|---|
| [Khelfane Mohammed Abderrahmane](https://github.com/xXABDOUXx) |
| [Ghiat Ahmed](https://github.com/dampax) | 


