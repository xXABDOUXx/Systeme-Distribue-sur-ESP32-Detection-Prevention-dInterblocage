/**
 * @file    inter_project_n2and3.ino
 * @brief   Noeud Travailleur — Processus P2 (MY_ID=2) ou P3 (MY_ID=3)
 */

#include "Protocol.h"

// =============================================================================
//  CONFIG
// =============================================================================
#define MY_ID   3
#define MY_IDX  (MY_ID - 1)

// =============================================================================
//  BROCHAGE
// =============================================================================
#define PIN_REQ1   23
#define PIN_REQ2   22
#define PIN_REQ3   21
#define PIN_LIB     0
#define PIN_LED    2

// =============================================================================
//  ETATS
// =============================================================================
typedef enum : uint8_t { DEHORS=0, DEMANDEUR=1, DEDANS=2 } EtatProcessus;

// =============================================================================
//  SPINLOCK
// =============================================================================
static portMUX_TYPE gMux = portMUX_INITIALIZER_UNLOCKED;

// =============================================================================
//  ETAT DISTRIBUE LOCAL
// =============================================================================
int           detenteurs[4]     = {0,0,0,0};
int           ressourceAttendue = 0;
volatile bool ressourceConvoitee = false;
bool jeDetiens[4] = {false,false,false,false};

// =============================================================================
//  PREVENTION
// =============================================================================
volatile bool preventionActive = false;

bool violePrevention(uint8_t r) {
    if (!preventionActive) return false;
    int maxTenu = 0;
    for (int j=1;j<=3;j++) if(jeDetiens[j] && j>maxTenu) maxTenu=j;
    return ((int)r <= maxTenu);
}

EtatProcessus monEtat() {
    if (ressourceAttendue) return DEMANDEUR;
    for (int r=1;r<=3;r++) if(detenteurs[r]==MY_ID) return DEDANS;
    return DEHORS;
}

// =============================================================================
//  FLAGS (callback -> loop)
// =============================================================================
volatile bool ledDirty        = false;
volatile bool resetEtatFait   = false;
volatile bool resetGlobalRecu = false;
volatile bool preempteRecu    = false;

// =============================================================================
//  FIFO 8 SLOTS
// =============================================================================
#define DIFF_Q_SZ 8
struct EntreeDiff { TypeMessage type; uint8_t ressourceID; };
volatile EntreeDiff diffQ[DIFF_Q_SZ];
volatile uint8_t    diffQHead=0, diffQTail=0;

void enfileDiff(TypeMessage t, uint8_t r) {
    uint8_t n=(diffQTail+1)%DIFF_Q_SZ;
    if (n==diffQHead){Serial.printf("[P%d] WARN: diffQ pleine\n",MY_ID);return;}
    diffQ[diffQTail].type=t; diffQ[diffQTail].ressourceID=r; diffQTail=n;
}
bool defileDiff(TypeMessage* t, uint8_t* r) {
    if (diffQHead==diffQTail) return false;
    *t=diffQ[diffQHead].type;
    *r=diffQ[diffQHead].ressourceID;
    diffQHead=(diffQHead+1)%DIFF_Q_SZ;
    return true;
}

// =============================================================================
//  MODE AUTO
// =============================================================================
bool          modeAuto          = false;
bool          autoDemandeEnvoyee = false;
unsigned long autoDebutMs       = 0;
volatile uint8_t scenarioRecu   = 1;

#define AUTO_DELAI_MS   (MY_ID==2 ? 2500UL : 4000UL)
#define AUTO_FIN_MS     30000UL

// =============================================================================
//  WATCHDOG
// =============================================================================
unsigned long demandeurDepuisMs = 0;
#define WATCHDOG_MS  15000UL

// =============================================================================
//  BOUTONS
// =============================================================================
unsigned long debutSetupMs=0, dernierReqMs=0, libAppuiMs=0;
bool          libEnfonce=false;
#define ANTI_REBOND_MS  300
#define APPUI_LONG_MS  1000
#define GRACE_BOOT_MS   800

// =============================================================================
//  JOURNAL SERIE
// =============================================================================
void journalSerie(const char* fmt, ...) {
    char buf[80]; va_list a; va_start(a,fmt); vsnprintf(buf,80,fmt,a); va_end(a);
    Serial.printf("[T=%6lums][VC %u,%u,%u][P%d] %s\n",
                  millis(),vcLocal[0],vcLocal[1],vcLocal[2],MY_ID,buf);
}

// =============================================================================
//  LED
// =============================================================================
void majLED() {
    bool aff=(detenteurs[MY_ID]!=0);
    bool con=aff&&ressourceConvoitee;
    if      (con) digitalWrite(PIN_LED,(millis()/100)%2);
    else if (aff) digitalWrite(PIN_LED,HIGH);
    else          digitalWrite(PIN_LED,LOW);
}

// =============================================================================
//  DIFFUSION ESP-NOW
// =============================================================================
void diffuser(TypeMessage type, uint8_t ressourceID) {
    uint8_t b[]={0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
    portENTER_CRITICAL(&gMux);
    tickVC(MY_IDX);
    Message msg;
    msg.type=type; msg.emetteurID=MY_ID;
    msg.vc[0]=vcLocal[0]; msg.vc[1]=vcLocal[1]; msg.vc[2]=vcLocal[2];
    msg.ressourceID=ressourceID;
    portEXIT_CRITICAL(&gMux);
    esp_err_t e=esp_now_send(b,(uint8_t*)&msg,sizeof(msg));
    if (e) Serial.printf("[P%d] WARN diffuser t=%d r=%d e=%d\n",MY_ID,type,ressourceID,e);
}

// =============================================================================
//  OPERATIONS SUR LES RESSOURCES
// =============================================================================
void demanderRessource(uint8_t r) {
    if (r<1||r>3) return;
    portENTER_CRITICAL(&gMux);
    bool detient=(detenteurs[r]==MY_ID);
    bool attend=(ressourceAttendue!=0);
    bool libre=(detenteurs[r]==0);
    int  det_r=detenteurs[r];
    bool viol=violePrevention(r);
    int  maxTenu=0; for(int j=1;j<=3;j++) if(jeDetiens[j]&&j>maxTenu) maxTenu=j;
    portEXIT_CRITICAL(&gMux);

    if (detient){journalSerie("deja DEDANS SC(R%d)",r);return;}
    if (attend) {journalSerie("deja DEMANDEUR R%d — R%d ignore",ressourceAttendue,r);return;}
    if (viol)   {journalSerie("PREV: R%d bloque (max tenu=R%d)",r,maxTenu);return;}
    portENTER_CRITICAL(&gMux);
    if (libre){detenteurs[r]=MY_ID; demandeurDepuisMs=0; jeDetiens[r]=true;}
    else      {ressourceAttendue=r;  demandeurDepuisMs=millis();}
    portEXIT_CRITICAL(&gMux);
    if (libre){diffuser(MSG_SECTION,r); journalSerie("DEDANS SC(R%d)",r);}
    else      {diffuser(MSG_REQUETE,r); journalSerie("DEMANDEUR R%d (P%d)",r,det_r);}
}

void libererTout() {
    portENTER_CRITICAL(&gMux);
    uint8_t lib[4]={0,0,0,0};
    for (int r=1;r<=3;r++) if(jeDetiens[r]){
        jeDetiens[r]=false; detenteurs[r]=0; lib[r]=1;
    }
    uint8_t pending = ressourceAttendue;
    ressourceAttendue=0; ressourceConvoitee=false; demandeurDepuisMs=0;
    portEXIT_CRITICAL(&gMux);

    bool any=false;
    for (int r=1;r<=3;r++) if(lib[r]){
        diffuser(MSG_LIBERATION,r);
        journalSerie("LIB R%d",r);
        any=true;
    }
    if (pending!=0 && !lib[pending]) {
        diffuser(MSG_LIBERATION, pending);
        journalSerie("ANNULATION requete R%d",pending);
        any=true;
    }
    if (!any) journalSerie("rien a liberer");
}

void reinitialiser() {
    portENTER_CRITICAL(&gMux);
    for (int i=0;i<4;i++) detenteurs[i]=0;
    memset(jeDetiens,0,sizeof(jeDetiens));
    ressourceAttendue=0; ressourceConvoitee=false; demandeurDepuisMs=0;
    detenteurs[MY_ID]=MY_ID; jeDetiens[MY_ID]=true;
    memset(vcLocal, 0, sizeof(vcLocal));
    portEXIT_CRITICAL(&gMux);
    diffuser(MSG_SECTION,MY_ID);
    journalSerie("REINIT — DEDANS SC(R%d)",MY_ID);
}

// =============================================================================
//  DEMARRAGE / ARRET AUTO
// =============================================================================
void demarrerAutoMode() {
    modeAuto=true; autoDemandeEnvoyee=false; autoDebutMs=millis();
    portENTER_CRITICAL(&gMux);
    memset(vcLocal, 0, sizeof(vcLocal));
    portEXIT_CRITICAL(&gMux);
    uint8_t cible=CIBLE_AUTO[scenarioRecu][MY_ID];
    journalSerie("AUTO S%d demarre — cible R%d (0=aucune)",scenarioRecu,cible);
}
void arreterAutoMode() {
    modeAuto=false; journalSerie("MODE MANUEL");
}

// =============================================================================
//  CALLBACK DE RECEPTION ESP-NOW
// =============================================================================
void surReception(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
    if (len<(int)sizeof(Message)) return;
    Message msg; memcpy(&msg,data,sizeof(msg));
    if (msg.emetteurID<1||msg.emetteurID>3) return;
    if (msg.emetteurID==MY_ID) return;

    portENTER_CRITICAL_ISR(&gMux);
    syncVC(msg.vc, MY_IDX);

    switch (msg.type) {

        case MSG_SECTION:
            if (msg.ressourceID>=1&&msg.ressourceID<=3){
                detenteurs[msg.ressourceID]=msg.emetteurID;
                if (msg.ressourceID==MY_ID) ressourceConvoitee=false;
                if (msg.emetteurID!=MY_ID && jeDetiens[msg.ressourceID])
                    jeDetiens[msg.ressourceID]=false;
            } break;

        case MSG_LIBERATION:
            if (msg.ressourceID>=1&&msg.ressourceID<=3){
                if (detenteurs[msg.ressourceID]==msg.emetteurID)
                    detenteurs[msg.ressourceID]=0;
                if (msg.ressourceID==MY_ID) ressourceConvoitee=false;
                if (ressourceAttendue==(int)msg.ressourceID){
                    uint8_t r=ressourceAttendue;
                    ressourceAttendue=0; detenteurs[r]=MY_ID; jeDetiens[r]=true;
                    enfileDiff(MSG_SECTION,r);
                }
            } break;

        case MSG_REQUETE:
            if (msg.ressourceID==MY_ID) ressourceConvoitee=true;
            break;

        case MSG_PREEMPTION:
            if (msg.ressourceID==0){
                for (int r=1;r<=3;r++)
                    if (jeDetiens[r] && r!=MY_ID) enfileDiff(MSG_LIBERATION,r);
                if (ressourceAttendue!=0 && !jeDetiens[(int)ressourceAttendue])
                    enfileDiff(MSG_LIBERATION,(uint8_t)ressourceAttendue);
                for (int i=0;i<4;i++) detenteurs[i]=0;
                memset((void*)jeDetiens,0,sizeof(jeDetiens));
                ressourceAttendue=0; ressourceConvoitee=false; demandeurDepuisMs=0;
                detenteurs[MY_ID]=MY_ID; jeDetiens[MY_ID]=true;
                resetEtatFait=true;
                // FIX: si le scenario est deja arrive avant ce reset (out-of-order),
                // declencher immediatement l'auto mode.
                if (scenarioRecu >= 1 && scenarioRecu <= NB_SCENARIOS) {
                    enfileDiff(MSG_SECTION, MY_ID);
                    resetGlobalRecu = true;
                }
            } else if (msg.ressourceID==0xFF){
                for (int i=0;i<4;i++) detenteurs[i]=0;
                memset((void*)jeDetiens,0,sizeof(jeDetiens));
                ressourceAttendue=0; ressourceConvoitee=false; demandeurDepuisMs=0;
                preempteRecu=true;
            } else if (msg.ressourceID==MY_ID){
                for (int r=1;r<=3;r++)
                    if (jeDetiens[r]) enfileDiff(MSG_LIBERATION,r);
                if (ressourceAttendue!=0 && !jeDetiens[(int)ressourceAttendue])
                    enfileDiff(MSG_LIBERATION,(uint8_t)ressourceAttendue);
                for (int i=0;i<4;i++) detenteurs[i]=0;
                memset((void*)jeDetiens,0,sizeof(jeDetiens));
                ressourceAttendue=0; ressourceConvoitee=false; demandeurDepuisMs=0;
                preempteRecu=true;
            } else {
                uint8_t v=msg.ressourceID;
                for (int r=1;r<=3;r++) if(detenteurs[r]==v) detenteurs[r]=0;
                if (ressourceAttendue && detenteurs[ressourceAttendue]==0){
                    uint8_t r=ressourceAttendue;
                    ressourceAttendue=0; detenteurs[r]=MY_ID; jeDetiens[r]=true;
                    enfileDiff(MSG_SECTION,r);
                }
            } break;

        case MSG_SCENARIO:
            if (msg.ressourceID>=1&&msg.ressourceID<=NB_SCENARIOS) {
                scenarioRecu=msg.ressourceID;
                if (resetEtatFait) {
                    resetEtatFait=false;
                    modeAuto=false;
                    enfileDiff(MSG_SECTION,MY_ID);
                    resetGlobalRecu=true;
                }
            }
            break;

        case MSG_PREVENTION:
            preventionActive = (msg.ressourceID == 1);
            break;
    }

    portEXIT_CRITICAL_ISR(&gMux);
    ledDirty=true;
}

// =============================================================================
//  SETUP
// =============================================================================
void setup() {
    Serial.begin(115200);
    Serial.printf("\n=== Noeud %d — P%d — R%d — Horloge vectorielle ===\n",MY_ID,MY_ID,MY_ID);
    Serial.println("=== Chapitre 05 — Dr. Sebbah Abderrezzak ===\n");

    pinMode(PIN_REQ1,INPUT_PULLUP); pinMode(PIN_REQ2,INPUT_PULLUP);
    pinMode(PIN_REQ3,INPUT_PULLUP); pinMode(PIN_LIB,INPUT_PULLUP);
    pinMode(PIN_LED,OUTPUT); digitalWrite(PIN_LED,LOW);

    WiFi.mode(WIFI_STA);
    if (esp_now_init()!=ESP_OK){
        Serial.println("ERREUR FATALE: ESP-NOW init"); while(true) delay(1000);
    }
    esp_now_register_recv_cb(surReception);
    esp_now_peer_info_t pair={}; memset(pair.peer_addr,0xFF,6);
    pair.channel=0; pair.encrypt=false;
    if (esp_now_add_peer(&pair)!=ESP_OK)
        Serial.printf("[P%d] WARN add_peer failed\n",MY_ID);

    portENTER_CRITICAL(&gMux);
    detenteurs[MY_ID]=MY_ID; jeDetiens[MY_ID]=true;
    portEXIT_CRITICAL(&gMux);
    for (int i=0;i<3;i++){
        diffuser(MSG_SECTION,MY_ID);
        delay(30);
    }

    debutSetupMs=millis();
    journalSerie("Pret — DEDANS SC(R%d) — MANUEL — MAC: %s",MY_ID,WiFi.macAddress().c_str());
}

// =============================================================================
//  LOOP
// =============================================================================
void loop() {
    unsigned long now=millis();

    // 1. Reset global recu
    if (resetGlobalRecu) {
        resetGlobalRecu=false;
        portENTER_CRITICAL(&gMux);
        memset(vcLocal, 0, sizeof(vcLocal));
        portEXIT_CRITICAL(&gMux);
        TypeMessage qt; uint8_t qr;
        portENTER_CRITICAL(&gMux);
        bool has = defileDiff(&qt,&qr);
        portEXIT_CRITICAL(&gMux);
        while (has){
            diffuser(qt,qr);
            if (qt==MSG_LIBERATION) journalSerie("LIB R%d (pre-reset)",qr);
            if (qt==MSG_SECTION)    journalSerie("REINIT S%d — DEDANS SC(R%d)",scenarioRecu,qr);
            portENTER_CRITICAL(&gMux);
            has = defileDiff(&qt,&qr);
            portEXIT_CRITICAL(&gMux);
        }
        demarrerAutoMode();
        majLED();
    }

    // 2. Stop-auto ou preemption recue
    if (preempteRecu) {
        preempteRecu=false;
        TypeMessage qt; uint8_t qr;
        portENTER_CRITICAL(&gMux);
        bool has = defileDiff(&qt,&qr);
        portEXIT_CRITICAL(&gMux);
        while (has){
            if (qt==MSG_LIBERATION){
                diffuser(qt,qr);
                journalSerie("LIB R%d (stop/preempt)",qr);
            }
            portENTER_CRITICAL(&gMux);
            has = defileDiff(&qt,&qr);
            portEXIT_CRITICAL(&gMux);
        }
        portENTER_CRITICAL(&gMux);
        memset(vcLocal, 0, sizeof(vcLocal));
        portEXIT_CRITICAL(&gMux);
        if (modeAuto) arreterAutoMode();
        journalSerie("DEHORS — mode MANUEL");
        majLED();
    }

    // 3. Vider la file FIFO
    {
        TypeMessage t; uint8_t r;
        portENTER_CRITICAL(&gMux);
        bool has = defileDiff(&t,&r);
        portEXIT_CRITICAL(&gMux);
        while (has){
            diffuser(t,r);
            if (t==MSG_SECTION) journalSerie("DEDANS SC(R%d) auto-acq",r);
            portENTER_CRITICAL(&gMux);
            has = defileDiff(&t,&r);
            portEXIT_CRITICAL(&gMux);
        }
    }

    // 4. LED
    majLED();

    // 5. MODE AUTO
    if (modeAuto) {
        unsigned long el=now-autoDebutMs;
        uint8_t cible=CIBLE_AUTO[scenarioRecu][MY_ID];

        if (!autoDemandeEnvoyee && el >= AUTO_DELAI_MS) {
            autoDemandeEnvoyee=true;
            if (cible==0){
                journalSerie("AUTO S%d: R%d hors cycle — reste DEDANS",scenarioRecu,MY_ID);
            } else if (violePrevention(cible)) {
                journalSerie("AUTO S%d: PREV bloque R%d (detient R%d)",scenarioRecu,cible,MY_ID);
            } else {
                demanderRessource(cible);
                journalSerie("AUTO S%d: DEMANDEUR R%d",scenarioRecu,cible);
            }
        }

        if (el >= AUTO_FIN_MS){
            journalSerie("AUTO: timeout — retour MANUEL");
            arreterAutoMode();
        }

        delay(10); return;
    }

    // 6. Grace au demarrage
    if (now-debutSetupMs < GRACE_BOOT_MS){delay(10);return;}

    // 7. Boutons REQ
    bool b1=(digitalRead(PIN_REQ1)==LOW);
    bool b2=(digitalRead(PIN_REQ2)==LOW);
    bool b3=(digitalRead(PIN_REQ3)==LOW);
    bool bL=(digitalRead(PIN_LIB)==LOW);

    if ((b1||b2||b3)&&now-dernierReqMs>ANTI_REBOND_MS){
        dernierReqMs=now;
        if      (b1) demanderRessource(1);
        else if (b2) demanderRessource(2);
        else         demanderRessource(3);
    }

    // 8. Bouton LIB : court = liberer, long = MODE AUTO
    if (bL){
        if (!libEnfonce){libEnfonce=true;libAppuiMs=now;}
        else if (now-libAppuiMs>=APPUI_LONG_MS&&!modeAuto){
            libEnfonce=false;
            reinitialiser();
            demarrerAutoMode();
        }
    } else {
        if (libEnfonce){
            if (now-libAppuiMs<APPUI_LONG_MS) libererTout();
            libEnfonce=false;
        }
    }

    // 9. Watchdog DEMANDEUR
    if (ressourceAttendue&&demandeurDepuisMs&&now-demandeurDepuisMs>WATCHDOG_MS){
        journalSerie("WD: DEMANDEUR R%d depuis %lums",ressourceAttendue,now-demandeurDepuisMs);
        demandeurDepuisMs=now;
    }

    delay(10);
}