/**
 * @file    Protocol.h
 * @brief   Protocole partage — Systeme d'Exclusion Mutuelle Distribue (3 noeuds ESP32)
 */

#pragma once
#include <esp_now.h>
#include <WiFi.h>

// =============================================================================
//  HORLOGE VECTORIELLE
// =============================================================================
#define VC_SIZE  3

static uint32_t vcLocal[VC_SIZE] = {0, 0, 0};

inline void tickVC(uint8_t localIdx) {
    vcLocal[localIdx]++;
}

inline void syncVC(const uint32_t recv[VC_SIZE], uint8_t localIdx) {
    for (int i = 0; i < VC_SIZE; i++)
        if (recv[i] > vcLocal[i]) vcLocal[i] = recv[i];
    vcLocal[localIdx]++;
}

// =============================================================================
//  TYPES DE MESSAGES
// =============================================================================
typedef enum : uint8_t {
    MSG_REQUETE    = 1,
    MSG_SECTION    = 2,
    MSG_LIBERATION = 3,
    MSG_PREEMPTION = 4,
    MSG_SCENARIO   = 5,
    MSG_PREVENTION = 6,
} TypeMessage;

// =============================================================================
//  TRAME DE MESSAGE  (15 octets, packed)
// =============================================================================
typedef struct __attribute__((packed)) {
    TypeMessage type;
    uint8_t     emetteurID;
    uint32_t    vc[VC_SIZE];
    uint8_t     ressourceID;
} Message;

// =============================================================================
//  TABLE DES SCENARIOS AUTOMATIQUES
// =============================================================================
#define NB_SCENARIOS  3

static const uint8_t CIBLE_AUTO[NB_SCENARIOS + 1][4] = {
    { 0, 0, 0, 0 },
    { 0, 2, 3, 1 },
    { 0, 2, 1, 0 },
    { 0, 3, 0, 1 },
};

static const char* NOM_SCENARIO[NB_SCENARIOS + 1] = {
    "",
    "S1: cycle P1-P2-P3",
    "S2: cycle P1<->P2 ",
    "S3: cycle P1<->P3 ",
};