# Chat Hub — Application de Chat Centralisée

Projet de Programmation Réseau — FSTS GI  
Réalisé en **C** avec l'API POSIX sockets + POSIX threads.

---

## Architecture

```
┌─────────────┐     TCP      ┌──────────────────┐     TCP      ┌─────────────┐
│  Client 1   │◄────────────►│                  │◄────────────►│  Client 2   │
│ chat_client │              │   Chat Hub       │              │ chat_client │
└─────────────┘              │  (chat_serverd)  │              └─────────────┘
                             │                  │
┌─────────────┐     TCP      │  • Table clients │     TCP      ┌─────────────┐
│  Client N   │◄────────────►│  • Mutex global  │◄────────────►│  Client 3   │
│ chat_client │              │  • 1 thread/cli. │              │ chat_client │
└─────────────┘              └──────────────────┘              └─────────────┘
                                      │
                               chat_history.log
```

### Serveur
- **1 thread par client** connecté (pas de blocage mutuel).
- **Table partagée** (`clients[]`) protégée par un mutex POSIX.
- **Thread heartbeat** : envoie un `PING` toutes les 30 s et déconnecte tout client qui ne répond pas.
- **Journalisation** dans `chat_history.log` (messages publics, privés, système).

### Client
- **Thread principal** : lit `stdin` et envoie les messages.
- **Thread de réception** : écoute le socket et affiche les messages en temps réel.

---

## Protocole de communication

Chaque message est une trame binaire :

```
┌────────┬───────────────────┬───────────────────┬──────────┬──────────────────┐
│ type   │ sender            │ receiver          │ body_len │ body             │
│ 1 octet│ 32 octets (NUL)   │ 32 octets (NUL)   │ 2 octets │ 0–512 octets     │
└────────┴───────────────────┴───────────────────┴──────────┴──────────────────┘
  Total en-tête : 67 octets    Body : jusqu'à 512 octets
```

| Type          | Valeur | Direction         | Description                          |
|---------------|--------|-------------------|--------------------------------------|
| MSG_CONNECT   | 1      | Client → Serveur  | Enregistrement du pseudo             |
| MSG_CONNECT_ACK | 2    | Serveur → Client  | Acceptation de la connexion          |
| MSG_PUBLIC    | 3      | Client ↔ Serveur  | Message diffusé à tous              |
| MSG_PRIVATE   | 4      | Client ↔ Serveur  | Message privé (receiver renseigné)  |
| MSG_SYSTEM    | 5      | Serveur → Client  | Notification (entrée/sortie)         |
| MSG_USERS     | 6      | Client → Serveur  | Demande de liste d'utilisateurs      |
| MSG_USERS_LIST| 7      | Serveur → Client  | Liste des pseudos connectés          |
| MSG_DISCONNECT| 8      | Client → Serveur  | Déconnexion propre                   |
| MSG_PING      | 9      | Serveur → Client  | Heartbeat                            |
| MSG_PONG      | 10     | Client → Serveur  | Réponse heartbeat                    |
| MSG_ERROR     | 11     | Serveur → Client  | Message d'erreur                     |

---

## Dépendances & Compilation

### Dépendances
- GCC ≥ 4.8 (ou Clang)
- POSIX threads (`-lpthread`)
- Linux / macOS (tout OS POSIX)

### Compilation

```bash
cd chat_hub
make
```

Cela produit deux exécutables : `chat_serverd` et `chat_client`.

---

## Exécution

### 1. Démarrer le serveur

```bash
./chat_serverd --port 5555
```

```
========================================
  Chat Hub démarré sur le port 5555
  Historique : chat_history.log
  Ctrl+C pour arrêter.
========================================
```

### 2. Connecter des clients (dans d'autres terminaux)

```bash
./chat_client --server localhost --port 5555
```

```
========================================
  Chat Hub Client
  Serveur : localhost:5555
========================================
Pseudo : Kamal
[INFO] Connecté en tant que Kamal
  Commandes : /msg <pseudo> <texte>  /users  /quit
```

---

## Commandes disponibles (côté client)

| Commande                  | Effet                                    |
|---------------------------|------------------------------------------|
| `texte`                   | Envoie un message public à tous          |
| `/msg <pseudo> <texte>`   | Envoie un message privé à `<pseudo>`     |
| `/users`                  | Affiche la liste des connectés           |
| `/quit`                   | Déconnexion propre                       |

---

## Scénarios de test

### Scénario 1 : Connexion normale et message public
1. Lancer le serveur sur le port 5555.
2. Connecter le client avec le pseudo `Kamal`.
3. Connecter un second client avec le pseudo `Said`.
4. `Kamal` tape `Bonjour tout le monde !` → `Said` voit le message.

### Scénario 2 : Message privé
1. `Kamal` tape `/msg Said Salut, c'est privé !`
2. Seul `Said` reçoit le message (les autres clients ne voient rien).

### Scénario 3 : Pseudo dupliqué
1. Un client tente de se connecter avec le pseudo `Kamal` déjà pris.
2. Il reçoit `[REFUSÉ] Pseudo déjà utilisé.` et la connexion est fermée.

### Scénario 4 : Déconnexion brutale
1. Tuer un client avec `Ctrl+C` ou `kill`.
2. Après 30 s (heartbeat), le serveur détecte l'absence de `PONG` et nettoie la table.
3. Les autres clients reçoivent `*** Kamal a quitté le chat. ***`.

### Scénario 5 : Liste des utilisateurs
1. Taper `/users` → le serveur répond avec tous les pseudos connectés.

---

## Choix techniques & justifications

| Choix              | Décision             | Justification                                                     |
|--------------------|----------------------|-------------------------------------------------------------------|
| Langage            | C                    | Contrôle bas niveau, adapté aux sockets POSIX, demande pédagogique |
| Protocole          | TCP                  | Garantit FIFO et livraison sans perte                             |
| Concurrence        | POSIX threads        | Un thread par client = code simple, pas de blocage croisé         |
| Format messages    | Trame binaire fixe   | Parsing O(1), pas d'ambiguïté de délimiteur                       |
| Heartbeat          | PING/PONG (30 s)     | Détecte les déconnexions brutales sans dépendre du TCP keepalive  |
| Journalisation     | Fichier texte        | Simple, consultable avec `cat`, `grep`, `tail -f`                 |

---

## Difficultés rencontrées

- **Affichage concurrent** : le thread de réception peut afficher un message pendant que l'utilisateur tape. Solution : effacement de la ligne courante via séquences ANSI (`\r\033[K`) et réaffichage du prompt.
- **Déconnexion brutale** : `read()` bloque indéfiniment si le client disparaît sans fermer le socket. Solution : heartbeat PING/PONG + `shutdown(SHUT_RDWR)` côté serveur.
- **Race conditions** : accès concurrent à la table `clients[]`. Solution : mutex global verrouillé sur chaque lecture/écriture.

---

## Extensions possibles

- Chiffrement des messages (TLS avec OpenSSL)
- Salons de discussion multiples (`/join`, `/leave`)
- Interface graphique (GTK, Qt, ncurses)
- Base de données pour l'historique (SQLite)
- Authentification par mot de passe
