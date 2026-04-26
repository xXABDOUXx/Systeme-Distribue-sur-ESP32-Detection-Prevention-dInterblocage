/**
 * @file    inter_project_n1.ino
 * @brief   Noeud 1 — Coordinateur & Processus P1
 */

#include <TFT_eSPI.h>
#include <SPI.h>
#include <Adafruit_NeoPixel.h>
#include "touch.h"
#include "Protocol.h"

// =============================================================================
//  MATERIEL
// =============================================================================
#define PIN_RGB        42
#define LUMIN_RGB      60
#define BOUTON_BOOT     0

Adafruit_NeoPixel ledRGB(1, PIN_RGB, NEO_GRB + NEO_KHZ800);
TFT_eSPI          ecran = TFT_eSPI();

// =============================================================================
//  PALETTE RGB565
// =============================================================================
#define C_FOND     0x0841
#define C_PANNEAU  0x10A2
#define C_BORDURE  0x4A69
#define C_BLANC    0xFFFF
#define C_ROUGE    0xF800
#define C_VERT     0x07E0
#define C_BLEU     0x1C9F
#define C_CYAN     0x07FF
#define C_JAUNE    0xFFE0
#define C_ORANGE   0xFD20
#define C_VIOLET   0x901A
#define C_GRIS_F   0x4208
#define C_GRIS_C   0xC618
#define C_ROUGE_F  0x7800
#define C_VERT_F   0x03E0

// =============================================================================
//  GEOMETRIE ECRAN (320x240, paysage)
// =============================================================================
#define GAR_X1     0
#define GAR_X2   158
#define GAR_L    158
#define TBL_X1   162
#define TBL_L    157
#define EN_TETE_Y   0
#define EN_TETE_H  22
#define GAR_Y      23
#define GAR_H     140
#define JOURNAL_Y 164
#define JOURNAL_H  36
#define BTN_Y     200
#define BTN_H      38
#define BTN_L      76
#define COL_P      42
#define COL_R     116
#define NOEUD_R    14

const int LIGNE_Y[4] = { 0, GAR_Y+22, GAR_Y+70, GAR_Y+118 };

#define BTN1_X   2
#define BTN2_X  80
#define BTN3_X 158
#define BTN4_X 236

// =============================================================================
//  FORWARD DECLARATIONS
// =============================================================================
void dessinerEnTete(bool dl);
void dessinerGAR(bool dl);
void dessinerTableauEtats(bool dl);
void dessinerJournal();
void dessinerBoutons(bool dl);
void majEcran();

// =============================================================================
//  ETATS
// =============================================================================
typedef enum : uint8_t { DEHORS=0, DEMANDEUR=1, DEDANS=2 } EtatProcessus;
typedef enum : uint8_t { RES_LIBRE=0, RES_AFFECTEE=1, RES_CONVOITEE=2 } EtatRessource;

// =============================================================================
//  SPINLOCK
// =============================================================================
static portMUX_TYPE gMux = portMUX_INITIALIZER_UNLOCKED;

// =============================================================================
//  ETAT DISTRIBUE GLOBAL
// =============================================================================
int           detenteurs[4] = {0,0,0,0};
int           enAttente[4]  = {0,0,0,0};
volatile bool interblocage  = false;

// =============================================================================
//  SNAPSHOTS POUR DESSIN THREAD-SAFE
// =============================================================================
int      drawDetenteurs[4] = {0};
int      drawEnAttente[4]  = {0};
bool     drawInterblocage  = false;
uint32_t drawVC[VC_SIZE]   = {0};

EtatProcessus drawEtatProcessus(int p) {
    if (p<1||p>3) return DEHORS;
    if (drawEnAttente[p]) return DEMANDEUR;
    for (int r=1;r<=3;r++) if (drawDetenteurs[r]==p) return DEDANS;
    return DEHORS;
}
EtatRessource drawEtatRessource(int r) {
    if (r<1||r>3) return RES_LIBRE;
    if (!drawDetenteurs[r]) return RES_LIBRE;
    for (int p=1;p<=3;p++) if (drawEnAttente[p]==r && drawDetenteurs[r]!=p) return RES_CONVOITEE;
    return RES_AFFECTEE;
}
bool drawDansLeCycle(int p) {
    if (p<1||p>3) return false;
    int ga[4]={0,0,0,0};
    for (int i=1;i<=3;i++)
        if (drawEnAttente[i]) { int j=drawDetenteurs[drawEnAttente[i]]; if (j&&j!=i) ga[i]=j; }
    bool vis[4]={}; int cur=p;
    while (cur&&!vis[cur]){vis[cur]=true;cur=ga[cur];}
    return (cur==p);
}

// =============================================================================
//  PREVENTION
// =============================================================================
bool preventionActive = false;

bool violePrevention_P1(uint8_t r) {
    if (!preventionActive) return false;
    int maxTenu = 0;
    for (int j=1;j<=3;j++) if(detenteurs[j]==1 && j>maxTenu) maxTenu=j;
    return ((int)r <= maxTenu);
}

void diffuserPrevention() {
    diffuser(MSG_PREVENTION, preventionActive ? 1 : 0);
}

void basculerPrevention() {
    preventionActive = !preventionActive;
    diffuserPrevention();
    consigner("PREV: %s", preventionActive ? "ACTIF (ordonnancement)" : "INACTIF");
    majEcran();
}

inline bool lireInterblocage() {
    portENTER_CRITICAL(&gMux);
    bool v = interblocage;
    portEXIT_CRITICAL(&gMux);
    return v;
}

unsigned long demandeurDepuis[4] = {0,0,0,0};
#define WATCHDOG_MS  15000UL

EtatProcessus etatProcessus(int p) {
    if (p<1||p>3) return DEHORS;
    if (enAttente[p]) return DEMANDEUR;
    for (int r=1;r<=3;r++) if (detenteurs[r]==p) return DEDANS;
    return DEHORS;
}
EtatRessource etatRessource(int r) {
    if (r<1||r>3) return RES_LIBRE;
    if (!detenteurs[r]) return RES_LIBRE;
    for (int p=1;p<=3;p++) if (enAttente[p]==r && detenteurs[r]!=p) return RES_CONVOITEE;
    return RES_AFFECTEE;
}

// =============================================================================
//  FLAGS DIRTY
// =============================================================================
volatile bool ecranDirty = false;
volatile bool ledDirty   = false;

// =============================================================================
//  FILE FIFO 8 SLOTS
// =============================================================================
#define DIFF_Q_SZ 8
struct EntreeDiff { TypeMessage type; uint8_t ressourceID; };
volatile EntreeDiff diffQ[DIFF_Q_SZ];
volatile uint8_t    diffQHead = 0, diffQTail = 0;

void enfileDiff(TypeMessage t, uint8_t r) {
    uint8_t n = (diffQTail+1) % DIFF_Q_SZ;
    if (n == diffQHead) { Serial.println("[N1] WARN: diffQ pleine"); return; }
    diffQ[diffQTail].type        = t;
    diffQ[diffQTail].ressourceID = r;
    diffQTail = n;
}
bool defileDiff(TypeMessage* t, uint8_t* r) {
    if (diffQHead == diffQTail) return false;
    *t = diffQ[diffQHead].type;
    *r = diffQ[diffQHead].ressourceID;
    diffQHead = (diffQHead+1) % DIFF_Q_SZ;
    return true;
}

// =============================================================================
//  JOURNAL
// =============================================================================
#define CAP_J 3
struct EntreeJ { uint32_t vc0; char txt[42]; };
EntreeJ journal[CAP_J];
uint8_t jTete = 0, jNb = 0;

void consigner(const char* fmt, ...) {
    char tmp[42]; va_list a; va_start(a,fmt); vsnprintf(tmp,42,fmt,a); va_end(a);
    portENTER_CRITICAL(&gMux);
    journal[jTete] = { vcLocal[0], "" };
    strncpy(journal[jTete].txt, tmp, 41);
    journal[jTete].txt[41] = '\0';
    jTete = (jTete+1) % CAP_J;
    if (jNb < CAP_J) jNb++;
    portEXIT_CRITICAL(&gMux);
    Serial.printf("[VC %u,%u,%u] %s\n", vcLocal[0],vcLocal[1],vcLocal[2], tmp);
}

void consigner_cb(const char* txt) {
    portENTER_CRITICAL_ISR(&gMux);
    journal[jTete] = { vcLocal[0], "" };
    strncpy(journal[jTete].txt, txt, 41);
    journal[jTete].txt[41] = '\0';
    jTete = (jTete+1) % CAP_J;
    if (jNb < CAP_J) jNb++;
    portEXIT_CRITICAL_ISR(&gMux);
}

// =============================================================================
//  MODE AUTO — TIMINGS RALENTIS
// =============================================================================
typedef enum : uint8_t {
    AUTO_IDLE=0, AUTO_RESETTING=1, AUTO_STABILIZE=2,
    AUTO_REQUESTING=3, AUTO_DEADLOCKED=4, AUTO_RESOLVING=5, AUTO_DONE=6,
} EtatAuto;

EtatAuto      etatAuto       = AUTO_IDLE;
bool          modeAuto       = false;
uint8_t       scenarioActuel = 1;
unsigned long autoTimerMs    = 0;
uint8_t       resetEnvois    = 0;
uint8_t       autoRetries    = 0;
uint8_t       preemptIdx     = 1;

#define AUTO_RESET_ITV_MS    300UL
#define AUTO_RESET_COUNT       3
#define AUTO_STABILIZE_MS   4000UL
#define AUTO_DL_TIMEOUT_MS  15000UL
#define AUTO_PREV_TIMEOUT_MS 10000UL
#define AUTO_SHOW_DL_MS     6000UL
#define AUTO_RESOLVE_TO_MS  6000UL
#define AUTO_DONE_MS        8000UL
#define AUTO_MAX_RETRY         3

unsigned long dernierTactile = 0, dernierBoot = 0;
#define DLY_TACTILE  350
#define DLY_BOOT     600

// =============================================================================
//  LED RGB
// =============================================================================
void rgbSet(uint8_t r, uint8_t g, uint8_t b) {
    ledRGB.setPixelColor(0, ledRGB.Color(r,g,b));
    ledRGB.show();
}
void majLED() {
    if (lireInterblocage()) return;
    portENTER_CRITICAL(&gMux);
    EtatProcessus ep = etatProcessus(1);
    portEXIT_CRITICAL(&gMux);
    switch (ep) {
        case DEMANDEUR: rgbSet(80,30, 0); break;
        case DEDANS:    rgbSet( 0,70, 0); break;
        default:        rgbSet( 0, 0,60); break;
    }
}

// =============================================================================
//  DIFFUSION ESP-NOW
// =============================================================================
void diffuser(TypeMessage type, uint8_t ressourceID) {
    uint8_t bcast[]={0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
    portENTER_CRITICAL(&gMux);
    tickVC(0);
    Message msg;
    msg.type        = type;
    msg.emetteurID  = 1;
    msg.vc[0]       = vcLocal[0];
    msg.vc[1]       = vcLocal[1];
    msg.vc[2]       = vcLocal[2];
    msg.ressourceID = ressourceID;
    portEXIT_CRITICAL(&gMux);
    esp_err_t e = esp_now_send(bcast,(uint8_t*)&msg,sizeof(msg));
    if (e) Serial.printf("[N1] WARN diffuser t=%d r=%d e=%d\n",type,ressourceID,e);
}

// =============================================================================
//  DETECTION D'INTERBLOCAGE
// =============================================================================
bool detecterInterblocage() {
    int ga[4]={0,0,0,0};
    for (int i=1;i<=3;i++)
        if (enAttente[i]) { int j=detenteurs[enAttente[i]]; if (j&&j!=i) ga[i]=j; }
    for (int o=1;o<=3;o++) {
        bool vis[4]={}; int cur=o;
        while (cur&&!vis[cur]){vis[cur]=true;cur=ga[cur];}
        if (cur==o) return true;
    }
    return false;
}
bool dansLeCycle(int p) {
    if (p<1||p>3) return false;
    int ga[4]={0,0,0,0};
    for (int i=1;i<=3;i++)
        if (enAttente[i]){int j=detenteurs[enAttente[i]]; if(j&&j!=i) ga[i]=j;}
    bool vis[4]={}; int cur=p;
    while (cur&&!vis[cur]){vis[cur]=true;cur=ga[cur];}
    return (cur==p);
}
int prochainDansCycle(int from) {
    for (int i=1;i<=3;i++){ int p=(from+i-1)%3+1; if(dansLeCycle(p)) return p; }
    return -1;
}

// =============================================================================
//  OPERATIONS SUR LES RESSOURCES
// =============================================================================
void demanderRessource(uint8_t r) {
    if (r<1||r>3) return;
    portENTER_CRITICAL(&gMux);
    bool detient = (detenteurs[r]==1);
    bool attend  = (enAttente[1]!=0);
    bool libre   = (detenteurs[r]==0);
    int  det_r   = detenteurs[r];
    int maxTenu=0;
    for(int j=1;j<=3;j++) if(detenteurs[j]==1 && j>maxTenu) maxTenu=j;
    bool viol = preventionActive && ((int)r <= maxTenu);
    portEXIT_CRITICAL(&gMux);

    if (detient) { consigner("P1 detient deja R%d",r); return; }
    if (attend)  { consigner("P1 DEMANDEUR R%d deja",enAttente[1]); return; }
    if (viol)    { consigner("PREV: R%d bloque (P1 max=R%d)",r,maxTenu); majEcran(); return; }
    portENTER_CRITICAL(&gMux);
    if (libre) { detenteurs[r]=1; demandeurDepuis[1]=0; }
    else       { enAttente[1]=r;  demandeurDepuis[1]=millis(); }
    bool avant=interblocage; interblocage=detecterInterblocage();
    portEXIT_CRITICAL(&gMux);
    if (libre) { diffuser(MSG_SECTION,r);  consigner("P1 DEDANS SC(R%d)",r); }
    else       { diffuser(MSG_REQUETE,r);  consigner("P1 DEMANDEUR R%d (P%d)",r,det_r); }
    if (!avant&&lireInterblocage()) consigner("** INTERBLOCAGE **");
    majLED(); majEcran();
}

void libererTout() {
    portENTER_CRITICAL(&gMux);
    uint8_t lib[4]={0,0,0,0};
    for (int r=1;r<=3;r++) if(detenteurs[r]==1){detenteurs[r]=0;lib[r]=1;}
    uint8_t pending = enAttente[1];
    enAttente[1]=0; demandeurDepuis[1]=0;
    interblocage=detecterInterblocage();
    portEXIT_CRITICAL(&gMux);
    bool any=false;
    for (int r=1;r<=3;r++) if(lib[r]){diffuser(MSG_LIBERATION,r);consigner("P1 LIB R%d",r);any=true;}
    if (pending!=0 && !lib[pending]) {
        diffuser(MSG_LIBERATION,pending);
        consigner("P1 ANNULE requete R%d",pending);
        any=true;
    }
    if (!any) consigner("P1 rien a liberer");
    majLED(); majEcran();
}

void preempter(uint8_t v) {
    if (v<1||v>3) return;
    portENTER_CRITICAL(&gMux);
    tickVC(0);
    Message km; km.type=MSG_PREEMPTION; km.emetteurID=1;
    km.vc[0]=vcLocal[0];km.vc[1]=vcLocal[1];km.vc[2]=vcLocal[2]; km.ressourceID=v;
    portEXIT_CRITICAL(&gMux);
    uint8_t b[]={0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
    esp_err_t e=esp_now_send(b,(uint8_t*)&km,sizeof(km));
    if (e) Serial.printf("[N1] WARN preempter err=%d\n",e);
    uint8_t autoR=0;
    portENTER_CRITICAL(&gMux);
    for (int r=1;r<=3;r++) if(detenteurs[r]==v) detenteurs[r]=0;
    enAttente[v]=0; demandeurDepuis[v]=0;
    if (enAttente[1]&&detenteurs[enAttente[1]]==0){
        autoR=enAttente[1]; enAttente[1]=0; detenteurs[autoR]=1; demandeurDepuis[1]=0;
    }
    interblocage=detecterInterblocage();
    portEXIT_CRITICAL(&gMux);
    if (autoR){diffuser(MSG_SECTION,autoR);consigner("P1 DEDANS R%d post-preempt",autoR);}
    consigner("PREEMPTION P%d",v);
    majLED(); majEcran();
}

void reinitialiserLocal() {
    portENTER_CRITICAL(&gMux);
    for (int i=0;i<4;i++){detenteurs[i]=0;enAttente[i]=0;demandeurDepuis[i]=0;}
    detenteurs[1]=1; interblocage=false;
    portEXIT_CRITICAL(&gMux);
}

void broadcastResetOnly() {
    uint8_t b[]={0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
    portENTER_CRITICAL(&gMux);
    tickVC(0);
    Message rm; rm.type=MSG_PREEMPTION; rm.emetteurID=1;
    rm.vc[0]=vcLocal[0];rm.vc[1]=vcLocal[1];rm.vc[2]=vcLocal[2]; rm.ressourceID=0;
    portEXIT_CRITICAL(&gMux);
    esp_now_send(b,(uint8_t*)&rm,sizeof(rm));
    delay(5);
    diffuser(MSG_SECTION, 1);
}

void broadcastScenario(uint8_t scenario) {
    uint8_t b[]={0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
    diffuser(MSG_PREVENTION, preventionActive ? 1 : 0);
    delay(8);
    diffuser(MSG_SECTION, 1);
    delay(8);
    portENTER_CRITICAL(&gMux);
    tickVC(0);
    Message sm; sm.type=MSG_SCENARIO; sm.emetteurID=1;
    sm.vc[0]=vcLocal[0];sm.vc[1]=vcLocal[1];sm.vc[2]=vcLocal[2]; sm.ressourceID=scenario;
    portEXIT_CRITICAL(&gMux);
    esp_now_send(b,(uint8_t*)&sm,sizeof(sm));
    Serial.printf("[N1] MSG_SCENARIO %d PREV=%s\n", scenario, preventionActive?"ON":"OFF");
}

// =============================================================================
//  MACHINE D'ETATS AUTO
// =============================================================================
void demarrerAuto() {
    // FIX: ne PAS resetter VC ici — on le fait dans AUTO_RESETTING au premier envoi
    // pour synchroniser le reset avec N2/N3.
    portENTER_CRITICAL(&gMux);
    for (int i=0;i<4;i++){detenteurs[i]=0;enAttente[i]=0;demandeurDepuis[i]=0;}
    detenteurs[1]=1; interblocage=false;
    portEXIT_CRITICAL(&gMux);
    modeAuto=true; etatAuto=AUTO_RESETTING;
    autoTimerMs=millis(); resetEnvois=0; autoRetries=0; preemptIdx=1;
    consigner("=== AUTO S%d ===", scenarioActuel); majEcran();
}

void arreterAuto() {
    modeAuto=false; etatAuto=AUTO_IDLE; scenarioActuel=1;
    portENTER_CRITICAL(&gMux);
    for (int i=0;i<4;i++){detenteurs[i]=0;enAttente[i]=0;demandeurDepuis[i]=0;}
    interblocage=false;
    portEXIT_CRITICAL(&gMux);
    uint8_t b[]={0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
    portENTER_CRITICAL(&gMux);
    tickVC(0);
    Message rm; rm.type=MSG_PREEMPTION; rm.emetteurID=1;
    rm.vc[0]=vcLocal[0]; rm.vc[1]=vcLocal[1]; rm.vc[2]=vcLocal[2];
    rm.ressourceID=0xFF;
    portEXIT_CRITICAL(&gMux);
    esp_now_send(b,(uint8_t*)&rm,sizeof(rm));
    delay(30);
    portENTER_CRITICAL(&gMux);
    memset(vcLocal, 0, sizeof(vcLocal));
    portEXIT_CRITICAL(&gMux);
    consigner("=== MODE MANUEL — TOUS DEHORS ==="); majLED(); majEcran();
}

void gererModeAuto() {
    unsigned long now=millis();
    switch (etatAuto) {

        case AUTO_IDLE: break;

        case AUTO_RESETTING:
            if (resetEnvois == 0) {
                // FIX: reset VC au premier envoi, pas avant — synchro avec N2/N3
                reinitialiserLocal();
                portENTER_CRITICAL(&gMux);
                memset(vcLocal, 0, sizeof(vcLocal));
                portEXIT_CRITICAL(&gMux);
            }
            if (now-autoTimerMs >= AUTO_RESET_ITV_MS) {
                autoTimerMs=now;
                broadcastResetOnly();
                resetEnvois++;
                Serial.printf("[N1] AUTO S%d reset %d/%d\n",scenarioActuel,resetEnvois,AUTO_RESET_COUNT);
                if (resetEnvois >= AUTO_RESET_COUNT) {
                    broadcastScenario(scenarioActuel);
                    etatAuto=AUTO_STABILIZE; autoTimerMs=now;
                    consigner("Reset x%d S%d — attente N2/N3",AUTO_RESET_COUNT,scenarioActuel);
                    majLED(); majEcran();
                }
            }
            break;

        case AUTO_STABILIZE: {
            portENTER_CRITICAL(&gMux);
            bool n2ok=(detenteurs[2]==2), n3ok=(detenteurs[3]==3);
            portEXIT_CRITICAL(&gMux);
            if (n2ok && n3ok) {
                etatAuto=AUTO_REQUESTING; autoTimerMs=now;
                uint8_t p1cible = CIBLE_AUTO[scenarioActuel][1];
                demanderRessource(p1cible);
                consigner("N2/N3 OK — P1 req R%d [%s]",p1cible,NOM_SCENARIO[scenarioActuel]);
            } else if (now-autoTimerMs >= AUTO_STABILIZE_MS) {
                Serial.printf("[N1] STABILIZE timeout N2=%s N3=%s retry=%d\n",
                              n2ok?"ok":"non",n3ok?"ok":"non",autoRetries);
                if (autoRetries < AUTO_MAX_RETRY) {
                    autoRetries++;
                    // FIX: reinitialiser l'etat avant de retry, sinon confirmations
                    // polluees d'un ancien essai faussent le prochain.
                    reinitialiserLocal();
                    portENTER_CRITICAL(&gMux);
                    memset(vcLocal, 0, sizeof(vcLocal));
                    portEXIT_CRITICAL(&gMux);
                    resetEnvois=0;
                    etatAuto=AUTO_RESETTING; autoTimerMs=now;
                    consigner("N2/N3 KO — retry %d/%d",autoRetries,AUTO_MAX_RETRY);
                } else { consigner("ECHEC: N2/N3 non detectes"); arreterAuto(); }
            }
            break;
        }

        case AUTO_REQUESTING:
            if (lireInterblocage()) {
                etatAuto=AUTO_DEADLOCKED; autoTimerMs=now;
                consigner("INTERBLOCAGE forme ! [%s]",NOM_SCENARIO[scenarioActuel]);
                majLED(); majEcran();
            } else if (preventionActive && now-autoTimerMs >= AUTO_PREV_TIMEOUT_MS) {
                etatAuto=AUTO_DONE; autoTimerMs=now;
                consigner("PREV: interblocage evite ! [%s]",NOM_SCENARIO[scenarioActuel]);
                majLED(); majEcran();
            } else if (!preventionActive && now-autoTimerMs >= AUTO_DL_TIMEOUT_MS) {
                Serial.printf("[N1] DEADLOCK timeout S%d retry=%d\n",scenarioActuel,autoRetries);
                if (autoRetries < AUTO_MAX_RETRY) {
                    autoRetries++;
                    reinitialiserLocal();
                    portENTER_CRITICAL(&gMux);
                    memset(vcLocal, 0, sizeof(vcLocal));
                    portEXIT_CRITICAL(&gMux);
                    resetEnvois=0; etatAuto=AUTO_RESETTING; autoTimerMs=now;
                    consigner("DL pas forme — retry %d/%d",autoRetries,AUTO_MAX_RETRY);
                } else { consigner("ECHEC: deadlock introuvable"); arreterAuto(); }
            }
            break;

        case AUTO_DEADLOCKED:
            if (now-autoTimerMs >= AUTO_SHOW_DL_MS) {
                etatAuto=AUTO_RESOLVING; autoTimerMs=now;
                preemptIdx=1;
                portENTER_CRITICAL(&gMux);
                for (int p=1;p<=3;p++) if(dansLeCycle(p)){preemptIdx=p;break;}
                portEXIT_CRITICAL(&gMux);
                preempter(preemptIdx);
            }
            break;

        case AUTO_RESOLVING:
            if (!lireInterblocage()) {
                etatAuto=AUTO_DONE; autoTimerMs=now;
                consigner("Resolu ! [%s]",NOM_SCENARIO[scenarioActuel]);
                majLED(); majEcran();
            } else if (now-autoTimerMs >= AUTO_RESOLVE_TO_MS) {
                portENTER_CRITICAL(&gMux);
                int p=prochainDansCycle((preemptIdx%3)+1);
                portEXIT_CRITICAL(&gMux);
                if (p>0 && p!=(int)preemptIdx) {
                    preemptIdx=p; consigner("Retry preemption P%d",preemptIdx);
                    preempter(preemptIdx);
                } else {
                    consigner("Cycle dur — re-reset");
                    reinitialiserLocal();
                    portENTER_CRITICAL(&gMux);
                    memset(vcLocal, 0, sizeof(vcLocal));
                    portEXIT_CRITICAL(&gMux);
                    autoRetries++; resetEnvois=0;
                    etatAuto=AUTO_RESETTING;
                }
                autoTimerMs=now;
            }
            break;

        case AUTO_DONE:
            if (now-autoTimerMs >= AUTO_DONE_MS) {
                int prev=scenarioActuel;
                scenarioActuel=(scenarioActuel % NB_SCENARIOS)+1;
                autoRetries=0; resetEnvois=0; preemptIdx=1;
                etatAuto=AUTO_RESETTING; autoTimerMs=now;
                consigner("S%d->S%d",prev,scenarioActuel);
                majEcran();
            }
            break;
    }
}

// =============================================================================
//  WATCHDOG
// =============================================================================
void gererWatchdog() {
    int nb=0;
    portENTER_CRITICAL(&gMux);
    for (int p=1;p<=3;p++) if(etatProcessus(p)==DEDANS) nb++;
    portEXIT_CRITICAL(&gMux);
    if (nb>1) { consigner("!! VIOLATION SURETE (%d DEDANS)",nb); ecranDirty=true; }
    unsigned long now=millis();
    portENTER_CRITICAL(&gMux);
    for (int p=1;p<=3;p++)
        if (enAttente[p]&&demandeurDepuis[p]&&now-demandeurDepuis[p]>WATCHDOG_MS) {
            Serial.printf("[N1] WD P%d DEMANDEUR R%d %lums\n",p,enAttente[p],now-demandeurDepuis[p]);
            demandeurDepuis[p]=now;
        }
    portEXIT_CRITICAL(&gMux);
}

// =============================================================================
//  DESSIN
// =============================================================================
void fleche(int x1,int y1,int x2,int y2,uint16_t c) {
    ecran.drawLine(x1,y1,x2,y2,c);
    float dx=x2-x1,dy=y2-y1,len=sqrtf(dx*dx+dy*dy);
    if (len<1.f) return; dx/=len; dy/=len;
    int ax=x2-(int)(dx*9),ay=y2-(int)(dy*9);
    ecran.fillTriangle(x2,y2,ax-(int)(dy*4),ay+(int)(dx*4),ax+(int)(dy*4),ay-(int)(dx*4),c);
}

void dessinerEnTete(bool dl) {
    uint16_t bg = dl ? C_ROUGE_F : C_PANNEAU;
    ecran.fillRect(0,EN_TETE_Y,320,EN_TETE_H,bg);
    ecran.drawFastHLine(0,EN_TETE_Y+EN_TETE_H-1,320,C_BORDURE);
    ecran.setTextSize(1);

    if (dl) {
        ecran.setTextColor(C_BLANC,C_ROUGE_F);
        ecran.drawString("INTERBLOCAGE — ATTENTE CIRCULAIRE",4,EN_TETE_Y+7);
    } else if (modeAuto) {
        const char* snom[]={"","RESET","ATTENTE","REQUETE","DEADLOCK","RESOLUT.","OK"};
        char buf[36]; snprintf(buf,sizeof(buf),"AUTO S%d:%s",scenarioActuel,
                               etatAuto<7?snom[etatAuto]:"?");
        ecran.setTextColor(C_JAUNE,C_PANNEAU);
        ecran.drawString(buf,4,EN_TETE_Y+7);
    } else {
        ecran.setTextColor(C_CYAN,C_PANNEAU);
        ecran.drawString("MODE MANUEL — EXCLUSION MUTUELLE",4,EN_TETE_Y+7);
    }

    char vc[20]; snprintf(vc,sizeof(vc),"[%u,%u,%u]",drawVC[0],drawVC[1],drawVC[2]);
    ecran.setTextColor(C_GRIS_C, dl ? C_ROUGE_F : C_PANNEAU);
    ecran.drawString(vc, 320-strlen(vc)*6-4, EN_TETE_Y+7);
}

void dessinerGAR(bool dl) {
    ecran.fillRect(GAR_X1,GAR_Y,GAR_L,GAR_H,C_FOND);
    ecran.setTextSize(1);
    ecran.setTextColor(C_GRIS_F,C_FOND);
    ecran.drawString("Pi",COL_P-4,GAR_Y+2);
    ecran.drawString("Ri",COL_R-4,GAR_Y+2);
    ecran.drawFastVLine(GAR_X2-1,GAR_Y,GAR_H,C_BORDURE);
    for (int i=1;i<=3;i++) {
        if (drawEnAttente[i])
            fleche(COL_P+NOEUD_R+1,LIGNE_Y[i],COL_R-NOEUD_R-1,LIGNE_Y[drawEnAttente[i]],C_ROUGE);
        if (drawDetenteurs[i])
            fleche(COL_R-NOEUD_R-1,LIGNE_Y[i],COL_P+NOEUD_R+1,LIGNE_Y[drawDetenteurs[i]],C_JAUNE);
    }
    const char* np[]={"","P1","P2","P3"};
    const char* nr[]={"","R1","R2","R3"};
    for (int i=1;i<=3;i++) {
        EtatProcessus ep=drawEtatProcessus(i);
        EtatRessource er=drawEtatRessource(i);
        uint16_t cf=(ep==DEMANDEUR)?C_ORANGE:(ep==DEDANS)?C_BLEU:C_GRIS_F;
        bool cy = dl && drawDansLeCycle(i);
        uint16_t cc=cy?C_ROUGE:C_BORDURE;
        ecran.fillCircle(COL_P,LIGNE_Y[i],NOEUD_R,cf);
        ecran.drawCircle(COL_P,LIGNE_Y[i],NOEUD_R,cc);
        ecran.drawCircle(COL_P,LIGNE_Y[i],NOEUD_R-1,cc);
        ecran.setTextColor(C_BLANC,cf); ecran.drawString(np[i],COL_P-6,LIGNE_Y[i]-4);
        uint16_t rf=(er==RES_LIBRE)?C_GRIS_F:(er==RES_CONVOITEE)?C_ORANGE:C_VERT_F;
        uint16_t rc=(er==RES_CONVOITEE)?C_ROUGE:C_BORDURE;
        ecran.fillRect(COL_R-NOEUD_R,LIGNE_Y[i]-NOEUD_R,NOEUD_R*2,NOEUD_R*2,rf);
        ecran.drawRect(COL_R-NOEUD_R,LIGNE_Y[i]-NOEUD_R,NOEUD_R*2,NOEUD_R*2,rc);
        ecran.setTextColor(C_BLANC,rf); ecran.drawString(nr[i],COL_R-6,LIGNE_Y[i]-4);
    }
}

void dessinerTableauEtats(bool dl) {
    ecran.fillRect(TBL_X1,GAR_Y,TBL_L,GAR_H,C_PANNEAU);
    ecran.setTextSize(1);
    ecran.setTextColor(C_GRIS_C,C_PANNEAU);
    ecran.drawString("PROC  ETAT       SC    ATT",TBL_X1+4,GAR_Y+4);
    ecran.drawFastHLine(TBL_X1,GAR_Y+14,TBL_L,C_BORDURE);
    const char* ne[]={"DEHORS   ","DEMANDEUR","DEDANS   "};
    const uint16_t ce[]={C_GRIS_F,C_ORANGE,C_BLEU};
    const char* np[]={"","P1","P2","P3"};
    int ty=GAR_Y+18;
    for (int p=1;p<=3;p++) {
        EtatProcessus ep=drawEtatProcessus(p);
        ecran.setTextColor(C_BLANC,C_PANNEAU); ecran.drawString(np[p],TBL_X1+4,ty);
        ecran.setTextColor(ce[ep],C_PANNEAU);  ecran.drawString(ne[ep],TBL_X1+22,ty);
        char sc[12]="—"; bool first=true;
        for (int r=1;r<=3;r++) if(drawDetenteurs[r]==p){
            if(first){snprintf(sc,12,"R%d",r);first=false;}
            else{char t[5];snprintf(t,5,",R%d",r);strncat(sc,t,11-strlen(sc));}
        }
        ecran.setTextColor(C_VERT,C_PANNEAU); ecran.drawString(sc,TBL_X1+84,ty);
        char att[6]="—"; if(drawEnAttente[p]) snprintf(att,6,"R%d",drawEnAttente[p]);
        ecran.setTextColor(C_ROUGE,C_PANNEAU); ecran.drawString(att,TBL_X1+116,ty);
        ecran.drawFastHLine(TBL_X1,ty+11,TBL_L,C_BORDURE); ty+=14;
    }
    ty+=4;
    ecran.setTextColor(C_GRIS_C,C_PANNEAU); ecran.drawString("Proprietes:",TBL_X1+4,ty); ty+=12;
    int nb=0; for(int p=1;p<=3;p++) if(drawEtatProcessus(p)==DEDANS) nb++;
    ecran.setTextColor(nb<=1?C_VERT:C_ROUGE,C_PANNEAU);
    ecran.drawString(nb<=1?"Surete    OK":"Surete   KO!",TBL_X1+4,ty);
    ecran.setTextColor(dl?C_ROUGE:C_VERT,C_PANNEAU);
    ecran.drawString(dl?"Vivacite KO!":"Vivacite  OK",TBL_X1+4,ty+11);
    if (modeAuto) {
        ty+=24;
        ecran.setTextColor(C_CYAN,C_PANNEAU);
        ecran.drawString(NOM_SCENARIO[scenarioActuel],TBL_X1+4,ty);
    }
    uint16_t prevBg = preventionActive ? 0x0460 : C_GRIS_F;
    ecran.fillRoundRect(TBL_X1+2, GAR_Y+124, TBL_L-4, 14, 3, prevBg);
    ecran.setTextColor(C_BLANC, prevBg);
    ecran.drawString(preventionActive ? "PREV: ACTIF [ORDONN.]" : "PREV: INACTIF  [TAP]",
                     TBL_X1+6, GAR_Y+128);
}

void dessinerJournal() {
    ecran.fillRect(0,JOURNAL_Y,320,JOURNAL_H,C_FOND);
    ecran.drawFastHLine(0,JOURNAL_Y,320,C_BORDURE);
    ecran.drawFastHLine(0,JOURNAL_Y+JOURNAL_H-1,320,C_BORDURE);
    portENTER_CRITICAL(&gMux);
    EntreeJ snap[CAP_J]; memcpy(snap,journal,sizeof(journal));
    uint8_t st=jTete,sn=jNb;
    portEXIT_CRITICAL(&gMux);
    ecran.setTextSize(1);
    int y=JOURNAL_Y+3;
    for (int k=0;k<min((int)sn,CAP_J);k++) {
        uint8_t idx=(st+CAP_J-1-k)%CAP_J;
        char lg[56]; snprintf(lg,56,"[%u] %s",snap[idx].vc0,snap[idx].txt);
        ecran.setTextColor(k==0?C_BLANC:C_GRIS_F,C_FOND);
        ecran.drawString(lg,4,y); y+=11;
        if (y>=JOURNAL_Y+JOURNAL_H-2) break;
    }
}

void dessinerBoutons(bool dl) {
    bool blq=(drawEtatProcessus(1)==DEMANDEUR);
    struct{const char*lbl;uint16_t bg;bool gr;}btns[4]={
        {"REQ R1",C_BLEU, blq||drawDetenteurs[1]==1},
        {"REQ R2",C_BLEU, blq||drawDetenteurs[2]==1},
        {"REQ R3",C_BLEU, blq||drawDetenteurs[3]==1},
        {dl?"PREEMPT":"LIBERER", dl?C_ROUGE:C_GRIS_F, false},
    };
    int xs[]={BTN1_X,BTN2_X,BTN3_X,BTN4_X};
    for (int i=0;i<4;i++) {
        uint16_t bg=btns[i].gr?C_GRIS_F:btns[i].bg;
        ecran.fillRoundRect(xs[i],BTN_Y,BTN_L,BTN_H,4,bg);
        ecran.drawRoundRect(xs[i],BTN_Y,BTN_L,BTN_H,4,btns[i].gr?C_BORDURE:C_BLANC);
        ecran.setTextColor(btns[i].gr?C_GRIS_C:C_BLANC,bg); ecran.setTextSize(1);
        int tw=strlen(btns[i].lbl)*6;
        ecran.drawString(btns[i].lbl,xs[i]+(BTN_L-tw)/2,BTN_Y+BTN_H/2-4);
    }
    uint16_t mb=modeAuto?C_VIOLET:C_PANNEAU;
    ecran.fillRoundRect(248,BTN_Y+22,68,14,3,mb);
    ecran.setTextColor(C_BLANC,mb);
    ecran.drawString(modeAuto?"AUTO":"MANUEL",modeAuto?260:254,BTN_Y+25);
}

void majEcran() {
    portENTER_CRITICAL(&gMux);
    memcpy(drawDetenteurs, detenteurs, sizeof(detenteurs));
    memcpy(drawEnAttente, enAttente, sizeof(enAttente));
    memcpy(drawVC, vcLocal, sizeof(vcLocal));
    drawInterblocage = interblocage;
    portEXIT_CRITICAL(&gMux);
    
    bool dl = drawInterblocage;
    dessinerEnTete(dl); dessinerGAR(dl); dessinerTableauEtats(dl);
    dessinerJournal(); dessinerBoutons(dl);
}

// =============================================================================
//  TACTILE
// =============================================================================
void gererTactile() {
    if (!touch_touched()) return;
    if (millis()-dernierTactile < DLY_TACTILE) return;
    dernierTactile=millis();
    int tx=touch_last_x,ty=touch_last_y;

    if (tx >= TBL_X1 && tx <= TBL_X1+TBL_L &&
        ty >= GAR_Y+120 && ty <= GAR_Y+140) {
        basculerPrevention();
        return;
    }
    bool dl = lireInterblocage();
    if (dl) {
        bool inCycle[4] = {false};
        portENTER_CRITICAL(&gMux);
        for (int p=1;p<=3;p++) inCycle[p] = dansLeCycle(p);
        portEXIT_CRITICAL(&gMux);
        for (int p=1;p<=3;p++) {
            int dx=tx-COL_P,dy=ty-LIGNE_Y[p];
            if (dx*dx+dy*dy<=(NOEUD_R+10)*(NOEUD_R+10) && inCycle[p]){
                preempter(p); return;
            }
        }
    }
    if (ty<BTN_Y||ty>BTN_Y+BTN_H) return;
    if      (tx>=BTN1_X&&tx<BTN1_X+BTN_L) demanderRessource(1);
    else if (tx>=BTN2_X&&tx<BTN2_X+BTN_L) demanderRessource(2);
    else if (tx>=BTN3_X&&tx<BTN3_X+BTN_L) demanderRessource(3);
    else if (tx>=BTN4_X&&tx<BTN4_X+BTN_L) {
        if (dl){
            bool inCycle[4] = {false};
            portENTER_CRITICAL(&gMux);
            for (int p=1;p<=3;p++) inCycle[p] = dansLeCycle(p);
            portEXIT_CRITICAL(&gMux);
            for (int p=1;p<=3;p++) if(inCycle[p]){preempter(p);return;}
        } else libererTout();
    }
}

// =============================================================================
//  CALLBACK DE RECEPTION ESP-NOW
// =============================================================================
void surReception(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
    if (len < (int)sizeof(Message)) return;
    Message msg; memcpy(&msg,data,sizeof(msg));
    if (msg.emetteurID<1||msg.emetteurID>3) return;
    if (msg.ressourceID>3 && msg.type!=MSG_SCENARIO
                          && msg.type!=MSG_PREEMPTION
                          && msg.type!=MSG_PREVENTION) return;
    if (msg.emetteurID==1 && msg.type!=MSG_PREEMPTION) return;

    portENTER_CRITICAL_ISR(&gMux);
    syncVC(msg.vc, 0);

    char log[42]="";

    switch (msg.type) {
        case MSG_REQUETE:
            if (msg.ressourceID>=1){
                enAttente[msg.emetteurID]=msg.ressourceID;
                snprintf(log,42,"P%d DEMANDEUR R%d",msg.emetteurID,msg.ressourceID);
            } break;

        case MSG_SECTION:
            if (msg.ressourceID>=1){
                detenteurs[msg.ressourceID]=msg.emetteurID;
                enAttente[msg.emetteurID]=0;
                snprintf(log,42,"P%d DEDANS SC(R%d)",msg.emetteurID,msg.ressourceID);
                if (msg.ressourceID == msg.emetteurID) {
                    for (int r=1;r<=3;r++)
                        if (detenteurs[r]==1) enfileDiff(MSG_SECTION,(uint8_t)r);
                }
            } break;

        case MSG_LIBERATION:
            if (msg.ressourceID>=1){
                if (detenteurs[msg.ressourceID]==msg.emetteurID)
                    detenteurs[msg.ressourceID]=0;
                if (enAttente[msg.emetteurID]==(int)msg.ressourceID)
                    enAttente[msg.emetteurID]=0;
                snprintf(log,42,"P%d DEHORS lib R%d",msg.emetteurID,msg.ressourceID);
                if (enAttente[1]==(int)msg.ressourceID){
                    uint8_t r=enAttente[1]; enAttente[1]=0; detenteurs[r]=1;
                    enfileDiff(MSG_SECTION,r);
                }
            } break;

        case MSG_PREEMPTION:
            if (msg.ressourceID==0){
                snprintf(log,42,"RESET echo ignore");
            } else if (msg.ressourceID>=1&&msg.ressourceID<=3){
                uint8_t v=msg.ressourceID;
                for (int r=1;r<=3;r++) if(detenteurs[r]==v) detenteurs[r]=0;
                enAttente[v]=0;
                snprintf(log,42,"P%d PREEMPTE (echo)",v);
                if (enAttente[1]&&detenteurs[enAttente[1]]==0){
                    uint8_t r=enAttente[1]; enAttente[1]=0; detenteurs[r]=1;
                    enfileDiff(MSG_SECTION,r);
                }
            } break;

        case MSG_SCENARIO:
            snprintf(log,42,"SCENARIO %d (echo)",msg.ressourceID);
            break;

        case MSG_PREVENTION:
            break;
    }

    bool avant=interblocage; interblocage=detecterInterblocage();
    portEXIT_CRITICAL_ISR(&gMux);

    if (log[0]) consigner_cb(log);
    if (!avant&&interblocage) consigner_cb("** INTERBLOCAGE **");
    ledDirty=true; ecranDirty=true;
}

// =============================================================================
//  SETUP
// =============================================================================
void setup() {
    Serial.begin(115200);
    Serial.println("\n=== Noeud 1 — Coordinateur + P1 ===");
    Serial.println("=== Horloge vectorielle [P1,P2,P3] ===\n");

    pinMode(BOUTON_BOOT,INPUT_PULLUP);
    ledRGB.begin(); ledRGB.setBrightness(LUMIN_RGB); rgbSet(0,0,60);

    ecran.init(); ecran.setRotation(1);
    ecran.fillScreen(C_FOND); ecran.setTextDatum(TL_DATUM);
    touch_init(ecran.width(),ecran.height(),ecran.getRotation());

    portENTER_CRITICAL(&gMux); detenteurs[1]=1; portEXIT_CRITICAL(&gMux);

    WiFi.mode(WIFI_STA);
    if (esp_now_init()!=ESP_OK){
        ecran.setTextColor(C_ROUGE,C_FOND); ecran.setTextSize(2);
        ecran.drawString("ERREUR ESP-NOW",30,110); while(true) delay(1000);
    }
    esp_now_register_recv_cb(surReception);
    esp_now_peer_info_t pair={}; memset(pair.peer_addr,0xFF,6);
    pair.channel=0; pair.encrypt=false;
    if (esp_now_add_peer(&pair)!=ESP_OK) Serial.println("[N1] WARN add_peer failed");

    for (int i=0;i<3;i++){
        diffuser(MSG_SECTION,1);
        delay(30);
    }
    consigner("N1 pret — P1 DEDANS SC(R1) — VC[P1,P2,P3]");
    majLED(); majEcran();
    Serial.println("MAC: "+WiFi.macAddress());
}

// =============================================================================
//  LOOP
// =============================================================================
void loop() {
    TypeMessage dt; uint8_t dr;
    portENTER_CRITICAL(&gMux);
    bool hasDiff = defileDiff(&dt,&dr);
    portEXIT_CRITICAL(&gMux);
    while (hasDiff) {
        diffuser(dt,dr);
        if (dt==MSG_SECTION) consigner("P1 DEDANS R%d (auto-acq)",dr);
        portENTER_CRITICAL(&gMux);
        hasDiff = defileDiff(&dt,&dr);
        portEXIT_CRITICAL(&gMux);
    }
    
    if (ledDirty)   {ledDirty=false;   majLED();}
    if (ecranDirty) {ecranDirty=false; majEcran();}
    
    if (lireInterblocage()) rgbSet((millis()/300)%2?80:15,0,0);
    
    if (digitalRead(BOUTON_BOOT)==LOW && millis()-dernierBoot>DLY_BOOT){
        dernierBoot=millis();
        if (!modeAuto) demarrerAuto();
        else           arreterAuto();
        return;
    }
    
    if (modeAuto) { gererModeAuto(); delay(10); return; }
    
    static unsigned long wd=0;
    if (millis()-wd>2000){wd=millis(); gererWatchdog();}
    
    gererTactile();
    delay(15);
}