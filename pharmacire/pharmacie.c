/* ============================================================================
 * MINI-PROJET C : PHARMACIE DE QUARTIER (SERVEUR C + INTERFACE WEB)
 * Structures : Liste chainee (Medicament), File FEFO (Lot), Pile LIFO (Mouvement)
 * Persistance : medicaments.txt, lots.txt, historique.txt
 * Windows : gcc -Wall -Wextra pharmacie.c -o pharmacie.exe -lws2_32
 * Linux   : gcc -Wall -Wextra pharmacie.c -o pharmacie
 * ============================================================================ */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>

#ifdef _WIN32
  #include <winsock2.h>
  typedef SOCKET sock_t;
  #define CLOSESOCK closesocket
  #define SOCK_ERR  INVALID_SOCKET
#else
  #include <unistd.h>
  #include <sys/socket.h>
  #include <netinet/in.h>
  typedef int sock_t;
  #define CLOSESOCK close
  #define SOCK_ERR  (-1)
#endif

#define MAX_TXT  50
#define MAX_QTE  1000000
#define PORT     8080
#define BUF_RESP 131072
#define JETON    "pharma-c-session-2026"

typedef struct { int jour, mois, annee; } Date;

typedef struct Lot {             /* File triee par peremption (FEFO) */
    char numero[MAX_TXT];
    int quantite;
    Date exp;
    double coutAchat;
    struct Lot *suivant;
} Lot;

typedef struct { Lot *tete, *queue; int nbLots; } FileLots;

typedef struct Medicament {      /* Liste chainee du catalogue */
    int id, seuil;
    char nom[MAX_TXT], categorie[MAX_TXT], forme[MAX_TXT];
    double prix;
    FileLots lots;
    struct Medicament *suivant;
} Medicament;

typedef struct Mouvement {       /* Pile LIFO pour l'historique */
    int type, idMed, quantite;   /* 1=Appro, 2=Vente, 3=Retrait */
    char nomMed[MAX_TXT], lot[MAX_TXT];
    Date dateMvt;
    double montant;
    struct Mouvement *suivant;
} Mouvement;

typedef struct { Mouvement *sommet; int nb; } PileMouvements;

/* --- 1. DATES, PARSING ET OUTILS JSON --- */
Date dateAujourdhui(void) {
    time_t now = time(NULL);
    struct tm *t = localtime(&now);
    Date d = {8, 12, 2026};
    if (t) { d.jour = t->tm_mday; d.mois = t->tm_mon + 1; d.annee = t->tm_year + 1900; }
    return d;
}

Date decalerDate(Date base, int jours) {
    struct tm t; memset(&t, 0, sizeof(t));
    t.tm_mday = base.jour + jours; t.tm_mon = base.mois - 1; t.tm_year = base.annee - 1900;
    mktime(&t);
    Date d = {t.tm_mday, t.tm_mon + 1, t.tm_year + 1900};
    return d;
}

int dateValide(Date d) {
    int jm[12] = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return (d.annee >= 2000 && d.annee <= 2100 && d.mois >= 1 && d.mois <= 12 &&
            d.jour >= 1 && d.jour <= jm[d.mois - 1]);
}

int comparerDates(Date a, Date b) {
    if (a.annee != b.annee) return a.annee - b.annee;
    return (a.mois != b.mois) ? (a.mois - b.mois) : (a.jour - b.jour);
}

long diffJours(Date a, Date b) {
    struct tm ta, tb; memset(&ta, 0, sizeof(ta)); memset(&tb, 0, sizeof(tb));
    ta.tm_mday = a.jour; ta.tm_mon = a.mois - 1; ta.tm_year = a.annee - 1900;
    tb.tm_mday = b.jour; tb.tm_mon = b.mois - 1; tb.tm_year = b.annee - 1900;
    return (long)(difftime(mktime(&ta), mktime(&tb)) / 86400.0);
}

int parseDateISO(const char *s, Date *d) {
    if (sscanf(s, "%d-%d-%d", &d->annee, &d->mois, &d->jour) == 3) return dateValide(*d);
    if (sscanf(s, "%d/%d/%d", &d->jour, &d->mois, &d->annee) == 3) return dateValide(*d);
    return 0;
}

int parseDouble(const char *s, double *out) {
    char tmp[64], *end = NULL; size_t i = 0;
    if (!s || !s[0]) return 0;
    while (*s == ' ') s++;
    for (; *s && i < sizeof(tmp) - 1; s++) tmp[i++] = (*s == ',') ? '.' : *s;
    tmp[i] = '\0';
    *out = strtod(tmp, &end);
    return (end != tmp && *end == '\0');
}

int parseInt(const char *s, int *out) {
    char *end = NULL; long v;
    if (!s || !s[0]) return 0;
    v = strtol(s, &end, 10);
    if (end == s || *end != '\0') return 0;
    *out = (int)v;
    return 1;
}

static int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    return (c >= 'A' && c <= 'F') ? 10 + (c - 'A') : 0;
}

void urlDecode(const char *src, char *dst, int maxLen) {
    int i = 0;
    while (*src && i < maxLen - 1) {
        if (*src == '%' && isxdigit((unsigned char)src[1]) && isxdigit((unsigned char)src[2])) {
            char ch = (char)(hexVal(src[1]) * 16 + hexVal(src[2]));
            dst[i++] = (ch == ';') ? ' ' : ch; src += 3;
        } else {
            dst[i++] = (*src == '+') ? ' ' : ((*src == ';') ? ' ' : *src); src++;
        }
    }
    dst[i] = '\0';
}

int getParam(const char *qs, const char *cle, char *out, int maxLen) {
    size_t klen = strlen(cle);
    const char *p = qs; out[0] = '\0';
    while (p && *p) {
        if (strncmp(p, cle, klen) == 0 && p[klen] == '=') {
            const char *val = p + klen + 1, *end = strchr(val, '&');
            char raw[256];
            size_t vlen = end ? (size_t)(end - val) : strlen(val);
            if (vlen >= sizeof(raw)) vlen = sizeof(raw) - 1;
            memcpy(raw, val, vlen); raw[vlen] = '\0';
            urlDecode(raw, out, maxLen);
            return 1;
        }
        p = strchr(p, '&'); if (p) p++;
    }
    return 0;
}

int contientCI(const char *texte, const char *motif) {
    size_t n = strlen(motif);
    if (!n) return 1;
    for (const char *p = texte; *p; p++) {
        size_t i = 0;
        while (i < n && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)motif[i])) i++;
        if (i == n) return 1;
    }
    return 0;
}

static void jsonStr(char *buf, size_t *pos, size_t cap, const char *s) {
    if (*pos + 2 >= cap) return;
    buf[(*pos)++] = '"';
    for (; *s && *pos + 3 < cap; s++) {
        if (*s == '"' || *s == '\\') { buf[(*pos)++] = '\\'; buf[(*pos)++] = *s; }
        else if ((unsigned char)*s >= 32) buf[(*pos)++] = *s;
    }
    buf[(*pos)++] = '"'; buf[*pos] = '\0';
}

/* --- 2. STRUCTURES : LISTE CHAINEE, FILE FEFO, PILE LIFO --- */
Medicament *rechercherMed(Medicament *l, int id) {
    for (; l; l = l->suivant) if (l->id == id) return l;
    return NULL;
}

int stockValide(Medicament *m, Date auj) {
    int s = 0;
    for (Lot *l = m->lots.tete; l; l = l->suivant)
        if (comparerDates(l->exp, auj) >= 0) s += l->quantite;
    return s;
}

int stockTotal(Medicament *m) {
    int s = 0;
    for (Lot *l = m->lots.tete; l; l = l->suivant) s += l->quantite;
    return s;
}

int ajouterMed(Medicament **liste, int id, const char *nom, const char *cat,
               const char *forme, double prix, int seuil) {
    Medicament *nouv, *tmp;
    if (id < 1 || id > MAX_QTE || !nom[0] || !cat[0] || !forme[0] || prix <= 0 || seuil < 0 || seuil > MAX_QTE)
        return 3;
    if (rechercherMed(*liste, id)) return 4;
    if (!(nouv = (Medicament *)malloc(sizeof(Medicament)))) return 10;
    nouv->id = id; nouv->prix = prix; nouv->seuil = seuil;
    strncpy(nouv->nom, nom, MAX_TXT - 1); nouv->nom[MAX_TXT - 1] = '\0';
    strncpy(nouv->categorie, cat, MAX_TXT - 1); nouv->categorie[MAX_TXT - 1] = '\0';
    strncpy(nouv->forme, forme, MAX_TXT - 1); nouv->forme[MAX_TXT - 1] = '\0';
    nouv->lots.tete = nouv->lots.queue = NULL; nouv->lots.nbLots = 0; nouv->suivant = NULL;
    if (!*liste) *liste = nouv;
    else { tmp = *liste; while (tmp->suivant) tmp = tmp->suivant; tmp->suivant = nouv; }
    return 1;
}

int modifierMed(Medicament *liste, int id, const char *nom, const char *cat,
                const char *forme, double prix, int seuil) {
    Medicament *m = rechercherMed(liste, id);
    if (!m) return 5;
    if (!nom[0] || !cat[0] || !forme[0] || prix <= 0 || seuil < 0 || seuil > MAX_QTE) return 3;
    strncpy(m->nom, nom, MAX_TXT - 1); m->nom[MAX_TXT - 1] = '\0';
    strncpy(m->categorie, cat, MAX_TXT - 1); m->categorie[MAX_TXT - 1] = '\0';
    strncpy(m->forme, forme, MAX_TXT - 1); m->forme[MAX_TXT - 1] = '\0';
    m->prix = prix; m->seuil = seuil;
    return 1;
}

int supprimerMed(Medicament **liste, PileMouvements *pile, int id) {
    Medicament *curr = *liste, *prev = NULL;
    while (curr && curr->id != id) { prev = curr; curr = curr->suivant; }
    if (!curr) return 5;
    if (curr->lots.nbLots > 0) return 11;
    for (Mouvement *mv = pile->sommet; mv; mv = mv->suivant)
        if (mv->idMed == id) return 11;
    if (!prev) *liste = curr->suivant; else prev->suivant = curr->suivant;
    free(curr);
    return 1;
}

int insererLotFEFO(FileLots *f, const char *num, int qte, Date exp, double cout) {
    Lot *l, *nouv;
    for (l = f->tete; l; l = l->suivant) {
        if (strcmp(l->numero, num) == 0) {
            if (comparerDates(l->exp, exp) != 0) return 8;
            if ((long)l->quantite + qte > MAX_QTE) return 9;
            l->quantite += qte; if (cout >= 0) l->coutAchat = cout;
            return 1;
        }
    }
    if (!(nouv = (Lot *)malloc(sizeof(Lot)))) return 10;
    strncpy(nouv->numero, num, MAX_TXT - 1); nouv->numero[MAX_TXT - 1] = '\0';
    nouv->quantite = qte; nouv->exp = exp; nouv->coutAchat = cout; nouv->suivant = NULL;
    if (!f->tete) f->tete = f->queue = nouv;
    else if (comparerDates(exp, f->tete->exp) < 0) { nouv->suivant = f->tete; f->tete = nouv; }
    else if (comparerDates(exp, f->queue->exp) >= 0) { f->queue->suivant = nouv; f->queue = nouv; }
    else {
        l = f->tete;
        while (l->suivant && comparerDates(l->suivant->exp, exp) <= 0) l = l->suivant;
        nouv->suivant = l->suivant; l->suivant = nouv;
    }
    f->nbLots++;
    return 1;
}

int empilerMvt(PileMouvements *pile, int type, int idMed, const char *nom,
               const char *lot, int qte, Date d, double montant) {
    Mouvement *nouv = (Mouvement *)malloc(sizeof(Mouvement));
    if (!nouv) return 0;
    nouv->type = type; nouv->idMed = idMed; nouv->quantite = qte;
    nouv->dateMvt = d; nouv->montant = montant;
    strncpy(nouv->nomMed, nom, MAX_TXT - 1); nouv->nomMed[MAX_TXT - 1] = '\0';
    strncpy(nouv->lot, lot, MAX_TXT - 1); nouv->lot[MAX_TXT - 1] = '\0';
    nouv->suivant = pile->sommet; pile->sommet = nouv; pile->nb++;
    return 1;
}

int approvisionner(Medicament *liste, PileMouvements *pile, Date auj,
                   int id, const char *lot, Date exp, double achat, int qte) {
    Medicament *m = rechercherMed(liste, id);
    int r;
    if (!m) return 5;
    if (!lot[0] || !dateValide(exp) || achat < 0 || qte < 1) return 3;
    if (qte > MAX_QTE) return 9;
    if (comparerDates(exp, auj) < 0) return 7;
    if ((r = insererLotFEFO(&m->lots, lot, qte, exp, achat)) != 1) return r;
    empilerMvt(pile, 1, m->id, m->nom, lot, qte, auj, qte * achat);
    return 1;
}

int vendreFEFO(Medicament *liste, PileMouvements *pile, Date auj, int id, int qte) {
    Medicament *m = rechercherMed(liste, id);
    int reste; Lot *curr, *prev = NULL;
    if (!m) return 5;
    if (qte < 1) return 3;
    if (qte > MAX_QTE) return 9;
    if (qte > stockValide(m, auj)) return 6;
    reste = qte; curr = m->lots.tete;
    while (curr && reste > 0) {
        if (comparerDates(curr->exp, auj) < 0) { prev = curr; curr = curr->suivant; }
        else {
            int p = (curr->quantite >= reste) ? reste : curr->quantite;
            curr->quantite -= p; reste -= p;
            empilerMvt(pile, 2, m->id, m->nom, curr->numero, p, auj, p * m->prix);
            if (curr->quantite == 0) {
                Lot *del = curr;
                if (!prev) m->lots.tete = curr->suivant; else prev->suivant = curr->suivant;
                if (curr == m->lots.queue) m->lots.queue = prev;
                curr = curr->suivant; free(del); m->lots.nbLots--;
            } else { prev = curr; curr = curr->suivant; }
        }
    }
    return 2;
}

int retirerPerimes(Medicament *liste, PileMouvements *pile, Date auj) {
    for (Medicament *m = liste; m; m = m->suivant) {
        Lot *curr = m->lots.tete, *prev = NULL;
        while (curr) {
            if (comparerDates(curr->exp, auj) < 0) {
                Lot *del = curr;
                empilerMvt(pile, 3, m->id, m->nom, curr->numero, curr->quantite, auj,
                           curr->coutAchat > 0 ? curr->quantite * curr->coutAchat : 0.0);
                if (!prev) m->lots.tete = curr->suivant; else prev->suivant = curr->suivant;
                if (curr == m->lots.queue) m->lots.queue = prev;
                curr = curr->suivant; free(del); m->lots.nbLots--;
            } else { prev = curr; curr = curr->suivant; }
        }
    }
    return 1;
}

int calculerAnomalies(Medicament *liste, PileMouvements *pile) {
    int anomalies = 0;
    for (Medicament *m = liste; m; m = m->suivant) {
        int net = 0;
        for (Mouvement *mv = pile->sommet; mv; mv = mv->suivant)
            if (mv->idMed == m->id) net += (mv->type == 1) ? mv->quantite : -mv->quantite;
        if (net != stockTotal(m)) anomalies++;
    }
    return anomalies;
}

/* --- 3. PERSISTANCE FICHIERS .TXT --- */
static void sauvPileRec(FILE *f, Mouvement *m) {
    if (!m) return;
    sauvPileRec(f, m->suivant);
    fprintf(f, "%d;%d;%s;%s;%d;%d;%d;%d;%.2f\n", m->type, m->idMed, m->nomMed, m->lot,
            m->quantite, m->dateMvt.jour, m->dateMvt.mois, m->dateMvt.annee, m->montant);
}

int sauvegarder(Medicament *liste, PileMouvements *pile) {
    FILE *fm = fopen("medicaments.txt", "w"), *fl = fopen("lots.txt", "w"), *fh = fopen("historique.txt", "w");
    if (!fm || !fl || !fh) {
        if (fm) fclose(fm);
        if (fl) fclose(fl);
        if (fh) fclose(fh);
        return 0;
    }
    for (Medicament *m = liste; m; m = m->suivant) {
        fprintf(fm, "%d;%s;%s;%s;%.2f;%d\n", m->id, m->nom, m->categorie, m->forme, m->prix, m->seuil);
        for (Lot *l = m->lots.tete; l; l = l->suivant)
            fprintf(fl, "%d;%s;%d;%d;%d;%d;%.2f\n", m->id, l->numero, l->quantite,
                    l->exp.jour, l->exp.mois, l->exp.annee, l->coutAchat);
    }
    sauvPileRec(fh, pile->sommet);
    fclose(fm); fclose(fl); fclose(fh);
    return 1;
}

void initialiserDemo(Medicament **liste, PileMouvements *pile, Date auj) {
    Medicament *m;
    Date dP = decalerDate(auj, 30), dL1 = decalerDate(auj, 240), dPer = decalerDate(auj, -25);
    Date dL2 = decalerDate(auj, 180), dL3 = decalerDate(auj, 300);
    Date h1 = decalerDate(auj, -40), h2 = decalerDate(auj, -20), h3 = decalerDate(auj, -10), h4 = decalerDate(auj, -3);
    ajouterMed(liste, 1, "Doliprane 1000mg", "Antalgique", "Comprime", 3.50, 15);
    ajouterMed(liste, 2, "Amoxicilline 500mg", "Antibiotique", "Gelule", 9.20, 10);
    ajouterMed(liste, 3, "Vitamine C 500mg", "Vitamines", "Comprime effervescent", 6.00, 20);
    if ((m = rechercherMed(*liste, 1))) {
        insererLotFEFO(&m->lots, "LOT-A1", 12, dP, 2.10); insererLotFEFO(&m->lots, "LOT-A2", 30, dL1, 2.00);
        empilerMvt(pile, 1, 1, m->nom, "LOT-A1", 20, h1, 42.00);
        empilerMvt(pile, 1, 1, m->nom, "LOT-A2", 30, h2, 60.00);
        empilerMvt(pile, 2, 1, m->nom, "LOT-A1", 8, h4, 28.00);
    }
    if ((m = rechercherMed(*liste, 2))) {
        insererLotFEFO(&m->lots, "LOT-B1", 5, dPer, 5.80); insererLotFEFO(&m->lots, "LOT-B2", 8, dL2, 6.00);
        empilerMvt(pile, 1, 2, m->nom, "LOT-B1", 5, h1, 29.00);
        empilerMvt(pile, 1, 2, m->nom, "LOT-B2", 8, h3, 48.00);
    }
    if ((m = rechercherMed(*liste, 3))) {
        insererLotFEFO(&m->lots, "LOT-C1", 25, dL3, 3.60);
        empilerMvt(pile, 1, 3, m->nom, "LOT-C1", 30, h2, 108.00);
        empilerMvt(pile, 2, 3, m->nom, "LOT-C1", 5, h4, 30.00);
    }
    sauvegarder(*liste, pile);
}

void charger(Medicament **liste, PileMouvements *pile, Date auj) {
    FILE *fm = fopen("medicaments.txt", "r"), *fl = fopen("lots.txt", "r"), *fh = fopen("historique.txt", "r");
    int id, seuil, qte, type; char nom[MAX_TXT], cat[MAX_TXT], forme[MAX_TXT], lot[MAX_TXT];
    double prix, cout, mnt; Date d;
    if (!fm) { if (fl) fclose(fl); if (fh) fclose(fh); initialiserDemo(liste, pile, auj); return; }
    while (fscanf(fm, "%d;%49[^;];%49[^;];%49[^;];%lf;%d\n", &id, nom, cat, forme, &prix, &seuil) == 6)
        ajouterMed(liste, id, nom, cat, forme, prix, seuil);
    fclose(fm);
    if (fl) {
        while (fscanf(fl, "%d;%49[^;];%d;%d;%d;%d;%lf\n", &id, lot, &qte, &d.jour, &d.mois, &d.annee, &cout) == 7) {
            Medicament *m = rechercherMed(*liste, id);
            if (m) insererLotFEFO(&m->lots, lot, qte, d, cout);
        }
        fclose(fl);
    }
    if (fh) {
        while (fscanf(fh, "%d;%d;%49[^;];%49[^;];%d;%d;%d;%d;%lf\n",
                      &type, &id, nom, lot, &qte, &d.jour, &d.mois, &d.annee, &mnt) == 9)
            empilerMvt(pile, type, id, nom, lot, qte, d, mnt);
        fclose(fh);
    }
}

void libererTout(Medicament *liste, PileMouvements *pile) {
    while (liste) {
        Medicament *ms = liste->suivant;
        while (liste->lots.tete) { Lot *ls = liste->lots.tete->suivant; free(liste->lots.tete); liste->lots.tete = ls; }
        free(liste); liste = ms;
    }
    while (pile->sommet) { Mouvement *s = pile->sommet->suivant; free(pile->sommet); pile->sommet = s; }
}

/* --- 4. API JSON POUR INDEX.HTML --- */
void jsonAccueil(char *buf, size_t cap, Medicament *liste, PileMouvements *pile, Date auj) {
    size_t pos = 0;
    int meds = 0, lots = 0, rupt = 0, proch = 0, perim = 0, inconn = 0, first = 1;
    double vAch = 0.0, vVnt = 0.0;
    for (Medicament *m = liste; m; m = m->suivant) {
        meds++; if (stockValide(m, auj) == 0) rupt++;
        for (Lot *l = m->lots.tete; l; l = l->suivant) {
            long dj = diffJours(l->exp, auj); lots++;
            if (dj < 0) perim++;
            else {
                if (dj <= 90) proch++;
                vVnt += l->quantite * m->prix;
                if (l->coutAchat > 0) vAch += l->quantite * l->coutAchat; else inconn += l->quantite;
            }
        }
    }
    pos += snprintf(buf + pos, cap - pos,
        "{\"meds\":%d,\"lots\":%d,\"ruptures\":%d,\"proches\":%d,\"perimes\":%d,"
        "\"achat\":\"%.2f DT\",\"vente\":\"%.2f DT\",\"marge\":\"%.2f DT\","
        "\"inconnues\":%d,\"anomalies\":%d,\"alertes\":[",
        meds, lots, rupt, proch, perim, vAch, vVnt, vVnt - vAch, inconn, calculerAnomalies(liste, pile));
    for (Medicament *m = liste; m && pos + 512 < cap; m = m->suivant) {
        int sv = stockValide(m, auj); char det[120];
        if (sv == 0 || sv <= m->seuil) {
            if (!first) buf[pos++] = ',';
            first = 0;
            snprintf(det, sizeof(det), "Stock valide : %d (seuil : %d)", sv, m->seuil);
            pos += snprintf(buf + pos, cap - pos, "{\"nom\":"); jsonStr(buf, &pos, cap, m->nom);
            pos += snprintf(buf + pos, cap - pos, ",\"detail\":"); jsonStr(buf, &pos, cap, det);
            pos += snprintf(buf + pos, cap - pos, ",\"niveau\":\"%s\",\"etat\":\"%s\"}",
                            sv == 0 ? "rouge" : "orange", sv == 0 ? "Rupture" : "Stock bas");
        }
        for (Lot *l = m->lots.tete; l && pos + 512 < cap; l = l->suivant) {
            long dj = diffJours(l->exp, auj);
            if (dj < 0 || dj <= 90) {
                if (!first) buf[pos++] = ',';
                first = 0;
                snprintf(det, sizeof(det), "Lot %s (%d u., exp. %02d/%02d/%04d)",
                         l->numero, l->quantite, l->exp.jour, l->exp.mois, l->exp.annee);
                pos += snprintf(buf + pos, cap - pos, "{\"nom\":"); jsonStr(buf, &pos, cap, m->nom);
                pos += snprintf(buf + pos, cap - pos, ",\"detail\":"); jsonStr(buf, &pos, cap, det);
                pos += snprintf(buf + pos, cap - pos, ",\"niveau\":\"%s\",\"etat\":\"%s\"}",
                                dj < 0 ? "rouge" : "orange", dj < 0 ? "Perime" : "Bientot perime");
            }
        }
    }
    pos += snprintf(buf + pos, cap - pos, "]}");
}

void jsonMedicaments(char *buf, size_t cap, Medicament *liste, Date auj, const char *q) {
    size_t pos = 0; int first = 1; buf[pos++] = '[';
    for (Medicament *m = liste; m && pos + 400 < cap; m = m->suivant) {
        char idStr[24]; snprintf(idStr, sizeof(idStr), "%d", m->id);
        if (q[0] && !contientCI(idStr, q) && !contientCI(m->nom, q) &&
            !contientCI(m->categorie, q) && !contientCI(m->forme, q)) continue;
        if (!first) buf[pos++] = ',';
        first = 0;
        pos += snprintf(buf + pos, cap - pos, "{\"id\":%d,\"nom\":", m->id); jsonStr(buf, &pos, cap, m->nom);
        pos += snprintf(buf + pos, cap - pos, ",\"categorie\":"); jsonStr(buf, &pos, cap, m->categorie);
        pos += snprintf(buf + pos, cap - pos, ",\"forme\":"); jsonStr(buf, &pos, cap, m->forme);
        pos += snprintf(buf + pos, cap - pos, ",\"prix\":\"%.2f DT\",\"stock\":%d,\"seuil\":%d}",
                        m->prix, stockValide(m, auj), m->seuil);
    }
    buf[pos++] = ']'; buf[pos] = '\0';
}

void jsonFiche(char *buf, size_t cap, Medicament *liste, Date auj, int id) {
    Medicament *m = rechercherMed(liste, id);
    size_t pos = 0; int first = 1;
    if (!m) { strcpy(buf, "{\"ok\":false}"); return; }
    pos += snprintf(buf + pos, cap - pos, "{\"ok\":true,\"id\":%d,\"nom\":", m->id); jsonStr(buf, &pos, cap, m->nom);
    pos += snprintf(buf + pos, cap - pos, ",\"categorie\":"); jsonStr(buf, &pos, cap, m->categorie);
    pos += snprintf(buf + pos, cap - pos, ",\"forme\":"); jsonStr(buf, &pos, cap, m->forme);
    pos += snprintf(buf + pos, cap - pos, ",\"prix\":\"%.2f\",\"seuil\":%d,\"lots\":[", m->prix, m->seuil);
    for (Lot *l = m->lots.tete; l && pos + 256 < cap; l = l->suivant) {
        long dj = diffJours(l->exp, auj);
        const char *niv = (dj < 0) ? "rouge" : (dj <= 90) ? "orange" : "vert";
        if (!first) buf[pos++] = ',';
        first = 0;
        pos += snprintf(buf + pos, cap - pos, "{\"numero\":"); jsonStr(buf, &pos, cap, l->numero);
        pos += snprintf(buf + pos, cap - pos,
            ",\"quantite\":%d,\"peremption\":\"%02d/%02d/%04d\",\"cout\":\"%.2f DT\",\"niveau\":\"%s\"}",
            l->quantite, l->exp.jour, l->exp.mois, l->exp.annee, l->coutAchat, niv);
    }
    pos += snprintf(buf + pos, cap - pos, "]}");
}

void jsonHistorique(char *buf, size_t cap, PileMouvements *pile, int fType, int hDu, Date du, int hAu, Date au) {
    size_t pos = 0; int first = 1; buf[pos++] = '[';
    for (Mouvement *mv = pile->sommet; mv && pos + 300 < cap; mv = mv->suivant) {
        if ((fType > 0 && mv->type != fType) || (hDu && comparerDates(mv->dateMvt, du) < 0) ||
            (hAu && comparerDates(mv->dateMvt, au) > 0)) continue;
        if (!first) buf[pos++] = ',';
        first = 0;
        pos += snprintf(buf + pos, cap - pos, "{\"date\":\"%02d/%02d/%04d\",\"type\":\"%s\",\"nom\":",
                        mv->dateMvt.jour, mv->dateMvt.mois, mv->dateMvt.annee,
                        mv->type == 1 ? "Appro" : mv->type == 2 ? "Vente" : "Retrait");
        jsonStr(buf, &pos, cap, mv->nomMed);
        pos += snprintf(buf + pos, cap - pos, ",\"lot\":"); jsonStr(buf, &pos, cap, mv->lot);
        pos += snprintf(buf + pos, cap - pos, ",\"quantite\":%d,\"montant\":\"%.2f DT\"}", mv->quantite, mv->montant);
    }
    buf[pos++] = ']'; buf[pos] = '\0';
}

typedef struct { int id, unites; char nom[MAX_TXT]; double montant; } TopItem;

void jsonRapport(char *buf, size_t cap, PileMouvements *pile, int hDu, Date du, int hAu, Date au) {
    TopItem items[256]; int nb = 0; double ca = 0.0; size_t pos = 0;
    for (Mouvement *mv = pile->sommet; mv; mv = mv->suivant) {
        int i;
        if (mv->type != 2 || (hDu && comparerDates(mv->dateMvt, du) < 0) ||
            (hAu && comparerDates(mv->dateMvt, au) > 0)) continue;
        ca += mv->montant;
        for (i = 0; i < nb; i++) if (items[i].id == mv->idMed) break;
        if (i < nb) { items[i].unites += mv->quantite; items[i].montant += mv->montant; }
        else if (nb < 256) {
            items[nb].id = mv->idMed; items[nb].unites = mv->quantite; items[nb].montant = mv->montant;
            strncpy(items[nb].nom, mv->nomMed, MAX_TXT - 1); items[nb].nom[MAX_TXT - 1] = '\0'; nb++;
        }
    }
    for (int i = 0; i < nb; i++)
        for (int j = i + 1; j < nb; j++)
            if (items[j].montant > items[i].montant) { TopItem t = items[i]; items[i] = items[j]; items[j] = t; }
    pos += snprintf(buf + pos, cap - pos, "{\"ca\":\"%.2f DT\",\"top\":[", ca);
    for (int i = 0; i < nb && i < 5; i++) {
        if (i > 0) buf[pos++] = ',';
        pos += snprintf(buf + pos, cap - pos, "{\"nom\":"); jsonStr(buf, &pos, cap, items[i].nom);
        pos += snprintf(buf + pos, cap - pos, ",\"unites\":%d,\"montant\":\"%.2f DT\"}", items[i].unites, items[i].montant);
    }
    pos += snprintf(buf + pos, cap - pos, "]}");
}

/* --- 5. SERVEUR HTTP LOCAL (GET + POST) --- */
static void envoyerHTTP(sock_t cli, const char *st, const char *ct, const char *body, size_t len) {
    char hdr[300];
    int hlen = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %s\r\nContent-Type: %s; charset=UTF-8\r\nContent-Length: %lu\r\nConnection: close\r\n\r\n",
        st, ct, (unsigned long)len);
    send(cli, hdr, hlen, 0);
    if (len > 0) send(cli, body, (int)len, 0);
}

static void servirFichier(sock_t cli, const char *nom, const char *ct) {
    FILE *f = fopen(nom, "rb");
    if (!f) { envoyerHTTP(cli, "404 Not Found", "text/plain", "Fichier introuvable.", 20); return; }
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    char *data = (char *)malloc((size_t)sz + 1);
    if (data) { size_t n = fread(data, 1, (size_t)sz, f); envoyerHTTP(cli, "200 OK", ct, data, n); free(data); }
    fclose(f);
}

static int lireRequete(sock_t cli, char *req, size_t cap) {
    size_t total = 0; int clen = 0; char *hdrEnd = NULL;
    while (total < cap - 1) {
        int n = recv(cli, req + total, (int)(cap - 1 - total), 0);
        if (n <= 0) break;
        total += (size_t)n; req[total] = '\0';
        if (!hdrEnd && (hdrEnd = strstr(req, "\r\n\r\n"))) {
            for (const char *p = req; p && p < hdrEnd; p = strstr(p, "\r\n")) {
                if (*p == '\r') p += 2;
                if (p < hdrEnd && (p[0] == 'C' || p[0] == 'c') && strlen(p) > 15) {
                    char k[16]; for (int i = 0; i < 15; i++) k[i] = (char)tolower((unsigned char)p[i]);
                    k[15] = '\0'; if (strcmp(k, "content-length:") == 0) { clen = atoi(p + 15); break; }
                }
            }
        }
        if (hdrEnd && total - (size_t)((hdrEnd + 4) - req) >= (size_t)clen) break;
    }
    return (int)total;
}

int main(void) {
    Medicament *catalogue = NULL; PileMouvements historique = {NULL, 0};
    Date auj = dateAujourdhui(); struct sockaddr_in addr; sock_t srv; int opt = 1;
    char *resp = (char *)malloc(BUF_RESP);
    if (!resp) return 1;
#ifdef _WIN32
    WSADATA wsa; if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) { free(resp); return 1; }
#endif
    charger(&catalogue, &historique, auj);
    if ((srv = socket(AF_INET, SOCK_STREAM, 0)) == SOCK_ERR) { free(resp); return 1; }
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET; addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); addr.sin_port = htons(PORT);
    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(srv, 10) < 0) {
        printf("Erreur : port %d deja utilise.\n", PORT); CLOSESOCK(srv); free(resp); return 1;
    }
    printf("Pharmacie de quartier demarree sur http://localhost:%d (Ctrl+C pour arreter)\n", PORT);
    fflush(stdout);
#ifdef _WIN32
    system("start http://localhost:8080");
#endif
    for (;;) {
        sock_t cli = accept(srv, NULL, NULL);
        char req[8192], method[12] = "", path[256] = "/", query[2048] = "";
        const char *body = "";
        if (cli == SOCK_ERR) continue;
        if (lireRequete(cli, req, sizeof(req)) <= 0) { CLOSESOCK(cli); continue; }
        char *hdrEnd = strstr(req, "\r\n\r\n"); if (hdrEnd) body = hdrEnd + 4;
        char *sp1 = strchr(req, ' '), *sp2 = sp1 ? strchr(sp1 + 1, ' ') : NULL;
        if (sp1 && sp2) {
            size_t ml = (size_t)(sp1 - req), ul = (size_t)(sp2 - (sp1 + 1)); char url[2304], *qm;
            if (ml >= sizeof(method)) ml = sizeof(method) - 1;
            memcpy(method, req, ml); method[ml] = '\0';
            if (ul >= sizeof(url)) ul = sizeof(url) - 1;
            memcpy(url, sp1 + 1, ul); url[ul] = '\0';
            if ((qm = strchr(url, '?'))) { *qm = '\0'; strncpy(query, qm + 1, sizeof(query) - 1); }
            strncpy(path, url, sizeof(path) - 1);
        }
        if (strcmp(method, "GET") == 0) {
            if (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0) servirFichier(cli, "index.html", "text/html");
            else if (strcmp(path, "/style.css") == 0) servirFichier(cli, "style.css", "text/css");
            else if (strcmp(path, "/api/session") == 0) {
                snprintf(resp, BUF_RESP, "{\"jeton\":\"%s\"}", JETON);
                envoyerHTTP(cli, "200 OK", "application/json", resp, strlen(resp));
            } else if (strcmp(path, "/api/accueil") == 0) {
                jsonAccueil(resp, BUF_RESP, catalogue, &historique, auj);
                envoyerHTTP(cli, "200 OK", "application/json", resp, strlen(resp));
            } else if (strcmp(path, "/api/medicaments") == 0) {
                char q[MAX_TXT]; getParam(query, "q", q, sizeof(q));
                jsonMedicaments(resp, BUF_RESP, catalogue, auj, q);
                envoyerHTTP(cli, "200 OK", "application/json", resp, strlen(resp));
            } else if (strcmp(path, "/api/fiche") == 0) {
                char s[32]; int id = 0; getParam(query, "id", s, sizeof(s)); parseInt(s, &id);
                jsonFiche(resp, BUF_RESP, catalogue, auj, id);
                envoyerHTTP(cli, "200 OK", "application/json", resp, strlen(resp));
            } else if (strcmp(path, "/api/historique") == 0 || strcmp(path, "/api/rapport") == 0) {
                char s[32]; int ft = 0, hDu = 0, hAu = 0; Date du = {0,0,0}, au = {0,0,0};
                if (getParam(query, "type", s, sizeof(s))) parseInt(s, &ft);
                if (getParam(query, "du", s, sizeof(s))) hDu = parseDateISO(s, &du);
                if (getParam(query, "au", s, sizeof(s))) hAu = parseDateISO(s, &au);
                if (strcmp(path, "/api/historique") == 0) jsonHistorique(resp, BUF_RESP, &historique, ft, hDu, du, hAu, au);
                else jsonRapport(resp, BUF_RESP, &historique, hDu, du, hAu, au);
                envoyerHTTP(cli, "200 OK", "application/json", resp, strlen(resp));
            } else envoyerHTTP(cli, "404 Not Found", "text/plain", "Not Found", 9);
        } else if (strcmp(method, "POST") == 0) {
            char jt[64], s[64], nom[MAX_TXT], cat[MAX_TXT], forme[MAX_TXT], lot[MAX_TXT];
            int msg = 3, id = 0, seuil = 0, qte = 0; double prix = 0.0, achat = 0.0; Date exp = {0,0,0};
            getParam(body, "jeton", jt, sizeof(jt));
            if (strcmp(jt, JETON) == 0) {
                if (strcmp(path, "/medicaments/ajouter") == 0 || strcmp(path, "/medicaments/modifier") == 0) {
                    int ok = (getParam(body, "id", s, sizeof(s)) && parseInt(s, &id)) &&
                             (getParam(body, "prix", s, sizeof(s)) && parseDouble(s, &prix)) &&
                             (getParam(body, "seuil", s, sizeof(s)) && parseInt(s, &seuil));
                    getParam(body, "nom", nom, sizeof(nom)); getParam(body, "categorie", cat, sizeof(cat));
                    getParam(body, "forme", forme, sizeof(forme));
                    if (ok) msg = (path[13] == 'a') ? ajouterMed(&catalogue, id, nom, cat, forme, prix, seuil)
                                                    : modifierMed(catalogue, id, nom, cat, forme, prix, seuil);
                } else if (strcmp(path, "/medicaments/supprimer") == 0) {
                    if (getParam(body, "id", s, sizeof(s)) && parseInt(s, &id)) msg = supprimerMed(&catalogue, &historique, id);
                } else if (strcmp(path, "/appro") == 0) {
                    int ok = (getParam(body, "id", s, sizeof(s)) && parseInt(s, &id)) &&
                             (getParam(body, "achat", s, sizeof(s)) && parseDouble(s, &achat)) &&
                             (getParam(body, "qte", s, sizeof(s)) && parseInt(s, &qte)) &&
                             (getParam(body, "date", s, sizeof(s)) && parseDateISO(s, &exp));
                    getParam(body, "lot", lot, sizeof(lot));
                    if (ok) msg = approvisionner(catalogue, &historique, auj, id, lot, exp, achat, qte);
                } else if (strcmp(path, "/vente") == 0) {
                    int ok = (getParam(body, "id", s, sizeof(s)) && parseInt(s, &id)) &&
                             (getParam(body, "qte", s, sizeof(s)) && parseInt(s, &qte));
                    if (ok) msg = vendreFEFO(catalogue, &historique, auj, id, qte);
                } else if (strcmp(path, "/retirer") == 0) {
                    msg = retirerPerimes(catalogue, &historique, auj);
                }
                if ((msg == 1 || msg == 2) && !sauvegarder(catalogue, &historique)) msg = 12;
            }
            snprintf(resp, BUF_RESP, "{\"msg\":%d}", msg);
            envoyerHTTP(cli, "200 OK", "application/json", resp, strlen(resp));
        } else envoyerHTTP(cli, "405 Method Not Allowed", "text/plain", "Method Not Allowed", 18);
        CLOSESOCK(cli);
    }
    CLOSESOCK(srv); libererTout(catalogue, &historique); free(resp);
#ifdef _WIN32
    WSACleanup();
#endif
    return 0;
}
