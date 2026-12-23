/* Host test of the mailbox repeat request. Builds the real esc.c and ecat_slv.c on a model of the
 * SyncManager 0 and 1 registers, and plays a master that loses the datagram of a mailbox read. */
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include "esc.h"
#include "ecat_slv.h"

uint8_t ESC_startmbxboot (uint8_t state);        /* not in esc.h */

/* ---- ESC model ---------------------------------------------------------------------------- */
#define SM_FULL 0x08
#define SM_REPEAT 0x02

static uint8_t reg[0x2000];
static uint32_t event;

static void sm_event (uint32_t bit) { event |= bit; }

void ESC_read (uint16_t address, void *buf, uint16_t len)
{
   memcpy (buf, &reg[address], len);
   for (int n = 0; n < 8; n++)
   {
      uint16_t activate = (uint16_t)(ESCREG_SM0ACTIVATE + (n << 3));
      if (address <= activate && activate < address + len) event &= ~(uint32_t)ESCREG_ALEVENT_SMCHANGE;
   }
   ESCvar.ALevent = (uint16_t)event;
}

void ESC_write (uint16_t address, void *buf, uint16_t len)
{
   memcpy (&reg[address], buf, len);
   if (address == MBX1_sma_b) event &= ~(uint32_t)ESCREG_ALEVENT_SM1;
   if (address <= MBX1_sme_b && MBX1_sme_b < address + len) reg[ESCREG_SM0STATUS + 8] |= SM_FULL;
   ESCvar.ALevent = (uint16_t)event;
}

void ESC_init (const esc_cfg_t * cfg) { (void)cfg; }
void ESC_reset (void) {}
void cb_get_inputs (void) {}
void cb_set_outputs (void) {}

static uint16_t filler;
static const _objd ofill[] = { {0, DTYPE_UNSIGNED16, 16, ATYPE_RW, "fill", 0, &filler} };
const _objectlist SDOobjects[] = {
   {0x3000, OTYPE_VAR, 0, 0, "fill", ofill},
   {0xffff, 0xffff, 0xff, 0xff, NULL, NULL},
};

/* ---- Master ------------------------------------------------------------------------------- */
static int failures;
#define CHECK(cond) do { if (!(cond)) { failures++; printf ("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static void configure_sm (int n, uint16_t start, uint16_t length, uint8_t control)
{
   uint8_t *sm = &reg[ESCREG_SM0 + 8 * n];
   sm[0] = (uint8_t)start;
   sm[1] = (uint8_t)(start >> 8);
   sm[2] = (uint8_t)length;
   sm[3] = (uint8_t)(length >> 8);
   sm[4] = control;
   sm[5] = 0;
   sm[6] = 1;
   sm[7] = 0;
}

/* Read the mailbox as the ESC serves it: the read empties it. Returns its first payload byte, 0
 * when it was empty. */
static uint8_t master_read (void)
{
   uint8_t *status = &reg[ESCREG_SM0STATUS + 8];
   if ((*status & SM_FULL) == 0) return 0;
   *status &= (uint8_t)~SM_FULL;
   sm_event (ESCREG_ALEVENT_SM1);
   return reg[MBX1_sma_b + ESC_MBXHSIZE];
}

static uint8_t master_requests_repeat (void)
{
   reg[ESCREG_SM0ACTIVATE + 8] ^= SM_REPEAT;
   sm_event (ESCREG_ALEVENT_SMCHANGE);
   return reg[ESCREG_SM0ACTIVATE + 8] & SM_REPEAT;
}

static uint8_t repeat_acknowledge (void) { return reg[ESCREG_SM0PDI + 8] & SM_REPEAT; }

/* ---- Slave -------------------------------------------------------------------------------- */
static void set_state (uint8_t state)
{
   ESCvar.ALstatus = state;
   ESCvar.ALcontrol = state;
   reg[ESCREG_ALCONTROL] = state;
   reg[ESCREG_ALSTATUS] = state;
}

static void poll (void) { for (int i = 0; i < 4; i++) ecat_slv_poll (); }

static void send (uint8_t payload)
{
   uint8_t n = ESC_claimbuffer ();
   CHECK (n != 0);
   _MBXh *header = (_MBXh *)&MBX[n * ESC_MBXSIZE];
   header->length = htoes ((uint16_t)1);
   header->mbxtype = MBXERR;
   MBX[n * ESC_MBXSIZE + ESC_MBXHSIZE] = payload;
   MBXcontrol[n].state = MBXstate_outreq;
}

static void start (uint8_t state)
{
   static esc_cfg_t config;
   memset (reg, 0, sizeof (reg));
   memset (&ESCvar, 0, sizeof (ESCvar));
   event = 0;
   ESC_config (&config);
   ESC_stopmbx ();
   configure_sm (0, MBX0_sma_b, MBX0_sml_b, MBX0_smc_b);
   configure_sm (1, MBX1_sma_b, MBX1_sml_b, MBX1_smc_b);
   uint8_t started = state == ESCboot ? ESC_startmbxboot (state) : ESC_startmbx (state);
   CHECK (started == state);
   set_state (state);
}

/* A read whose datagram is lost is repeated, each time the master asks, and the mailboxes after it
 * are sent as before. */
static void test_a_lost_read_is_repeated (uint8_t state)
{
   start (state);
   send (0x11);
   poll ();
   CHECK (master_read () == 0x11);
   poll ();
   CHECK (master_read () == 0);

   for (int i = 0; i < 2; i++)
   {
      uint8_t request = master_requests_repeat ();
      poll ();
      CHECK (repeat_acknowledge () == request);
      CHECK (master_read () == 0x11);
      poll ();
   }

   send (0x22);
   poll ();
   CHECK (master_read () == 0x22);
   poll ();
   CHECK (master_read () == 0);
}

/* A change that is no repeat request sends nothing again. */
static void test_another_change_repeats_nothing (uint8_t state)
{
   start (state);
   send (0x11);
   poll ();
   CHECK (master_read () == 0x11);
   poll ();
   sm_event (ESCREG_ALEVENT_SMCHANGE);
   poll ();
   CHECK (master_read () == 0);
}

int main (void)
{
   const struct { const char *name; uint8_t state; } states[] = { {"PRE-OP", ESCpreop}, {"BOOT", ESCboot} };
   for (int i = 0; i < 2; i++)
   {
      printf ("%s\n", states[i].name);
      test_a_lost_read_is_repeated (states[i].state);
      test_another_change_repeats_nothing (states[i].state);
   }
   printf (failures ? "%d checks failed\n" : "all passed\n", failures);
   return failures ? 1 : 0;
}
