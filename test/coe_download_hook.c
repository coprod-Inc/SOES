/* Host test of pre_entry_download_hook. Builds the real esc.c, esc_coe.c and ecat_slv.c, and
 * drives ESC_coeprocess() with hand-built mailbox requests. */
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include "esc.h"
#include "esc_coe.h"
#include "ecat_slv.h"

/* ---- HAL and application stubs ---------------------------------------------------------- */
void ESC_read (uint16_t address, void *buf, uint16_t len) { (void)address; memset (buf, 0, len); }
void ESC_write (uint16_t address, void *buf, uint16_t len) { (void)address; (void)buf; (void)len; }
void ESC_init (const esc_cfg_t * cfg) { (void)cfg; }
void ESC_reset (void) {}
void cb_get_inputs (void) {}
void cb_set_outputs (void) {}

/* ---- Object dictionary -------------------------------------------------------------------- */
static uint16_t var_2000 = 500;
static struct { uint8_t n; uint16_t a; uint32_t ro; uint32_t c; uint16_t pre; } rec = {4, 10, 7, 50, 3};
static struct { uint8_t n; uint16_t one; uint16_t five; } sparse = {5, 1, 5};
#define BIG_N 20
static struct { uint8_t n; uint32_t v[BIG_N]; } big;

static const _objd o2000[] = {
   {0, DTYPE_UNSIGNED16, 16, ATYPE_RW, "var", 0, &var_2000},
};
static const _objd o8000[] = {
   {0, DTYPE_UNSIGNED8, 8, ATYPE_RO, "n", 4, &rec.n},
   {1, DTYPE_UNSIGNED16, 16, ATYPE_RW, "a", 0, &rec.a},
   {2, DTYPE_UNSIGNED32, 32, ATYPE_RO, "ro", 0, &rec.ro},
   {3, DTYPE_UNSIGNED32, 32, ATYPE_RW, "c", 0, &rec.c},
   {4, DTYPE_UNSIGNED16, 16, ATYPE_RWpre, "pre", 0, &rec.pre},
};
static const _objd o8010[] = {
   {0, DTYPE_UNSIGNED8, 8, ATYPE_RO, "n", 5, &sparse.n},
   {1, DTYPE_UNSIGNED16, 16, ATYPE_RW, "one", 0, &sparse.one},
   {5, DTYPE_UNSIGNED16, 16, ATYPE_RW, "five", 0, &sparse.five},
};
static _objd o8020[BIG_N + 1];
const _objectlist SDOobjects[] = {
   {0x2000, OTYPE_VAR, 0, 0, "var", o2000},
   {0x8000, OTYPE_RECORD, 4, 0, "rec", o8000},
   {0x8010, OTYPE_RECORD, 2, 0, "sparse", o8010},
   {0x8020, OTYPE_RECORD, BIG_N, 0, "big", o8020},
   {0xffff, 0xffff, 0xff, 0xff, NULL, NULL},
};

/* ---- Hooks ----------------------------------------------------------------------------------- */
typedef struct { uint16_t index; uint8_t sub; uint32_t value; size_t size; uint16_t flags; } call_t;
static call_t calls[64];
static int n_calls, n_pre, n_post, n_abort;
static bool written_at_check_time;

static uint32_t load_le (const void * data, size_t size)
{
   uint32_t v = 0;
   memcpy (&v, data, size > 4 ? 4 : size);
   return v;
}

/* Limits: every checked value must be in [1, 1000], like a generated range check. */
static uint32_t entry_hook (uint16_t index, uint8_t sub, const void * data, size_t size, uint16_t flags)
{
   uint32_t value = load_le (data, size);
   if (n_calls < 64)
   {
      calls[n_calls] = (call_t){index, sub, value, size, flags};
   }
   n_calls++;
   if (value > 1000) return ABORT_VALUE_TOO_HIGH;
   if (value < 1) return ABORT_VALUE_TOO_LOW;
   return 0;
}
static uint32_t pre_hook (uint16_t i, uint8_t s, void * d, size_t z, uint16_t f)
{ (void)i; (void)s; (void)d; (void)z; (void)f; n_pre++; return 0; }
/* What the post-download hook answers: 0, or an abort code for a download it refuses after
 * looking at what was written (a relation between two entries, for example). */
static uint32_t post_abort;
static uint32_t post_hook (uint16_t i, uint8_t s, uint16_t f)
{ (void)i; (void)s; (void)f; n_post++; return post_abort; }
static void abort_hook (uint16_t i, uint8_t s, uint16_t f)
{ (void)i; (void)s; (void)f; n_abort++; }

/* ---- Mailbox driver -------------------------------------------------------------------------- */
static int failures;
#define CHECK(cond) do { if (!(cond)) { failures++; printf ("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static void reset_counters (void)
{
   n_calls = n_pre = n_post = n_abort = 0;
   written_at_check_time = false;
   memset (calls, 0, sizeof (calls));
}

static void clear_out (void)
{
   for (int i = 0; i < MBXBUFFERS; i++) MBXcontrol[i].state = MBXstate_idle;
}

/* Post a request and run the CoE handler. Returns the abort code of the answer, 0 for a normal
 * response, 0xFFFFFFFF when no answer was queued. */
static uint32_t run (const uint8_t * frame, size_t len)
{
   clear_out ();
   memset (MBX, 0, MBXSIZE);
   memcpy (MBX, frame, len);
   MBXcontrol[0].state = MBXstate_inclaim;
   ESC_coeprocess ();
   for (int i = 1; i < MBXBUFFERS; i++)
   {
      if (MBXcontrol[i].state == MBXstate_outreq)
      {
         _COEsdo * res = (_COEsdo *)&MBX[i * ESC_MBXSIZE];
         return (res->command == COE_COMMAND_SDOABORT) ? etohl (res->size) : 0;
      }
   }
   return 0xFFFFFFFFu;
}

/* Answers queued by the last run(). */
static int answers_queued (void)
{
   int n = 0;
   for (int i = 1; i < MBXBUFFERS; i++)
   {
      if (MBXcontrol[i].state == MBXstate_outreq) n++;
   }
   return n;
}

/* Buffers the last run() claimed for an answer and then did not send. */
static int buffers_left_claimed (void)
{
   int n = 0;
   for (int i = 1; i < MBXBUFFERS; i++)
   {
      if (MBXcontrol[i].state == MBXstate_outclaim) n++;
   }
   return n;
}

static size_t build_download (uint8_t * frame, uint16_t index, uint8_t sub, bool ca,
                              const uint8_t * data, uint32_t total, uint32_t in_frame)
{
   _COEsdo * req = (_COEsdo *)frame;
   memset (frame, 0, MBXSIZE);
   req->mbxheader.mbxtype = MBXCOE;
   req->coeheader.numberservice = htoes (COE_SDOREQUEST << 12);
   req->command = COE_COMMAND_DOWNLOADREQUEST | COE_SIZE_INDICATOR | (ca ? COE_COMPLETEACCESS : 0);
   req->index = htoes (index);
   req->subindex = sub;
   req->size = htoel (total);
   memcpy (frame + sizeof (_COEsdo), data, in_frame);
   req->mbxheader.length = htoes ((uint16_t)(COE_HEADERSIZE + in_frame));
   return sizeof (_COEsdo) + in_frame;
}

static uint32_t download (uint16_t index, uint8_t sub, bool ca, const void * data, uint32_t n)
{
   uint8_t frame[MBXSIZE];
   size_t len = build_download (frame, index, sub, ca, data, n, n);
   return run (frame, len);
}

static uint32_t download_expedited (uint16_t index, uint8_t sub, const void * data, uint32_t n)
{
   uint8_t frame[MBXSIZE];
   _COEsdo * req = (_COEsdo *)frame;
   memset (frame, 0, MBXSIZE);
   req->mbxheader.mbxtype = MBXCOE;
   req->mbxheader.length = htoes (COE_HEADERSIZE);
   req->coeheader.numberservice = htoes (COE_SDOREQUEST << 12);
   req->command = (uint8_t)(COE_COMMAND_DOWNLOADREQUEST | COE_SIZE_INDICATOR |
                            COE_EXPEDITED_INDICATOR | ((4U - n) << 2));
   req->index = htoes (index);
   req->subindex = sub;
   memcpy (&req->size, data, n);
   return run (frame, sizeof (_COEsdo));
}

/* Complete access of the big record in segments. Returns the answer to the last request sent. */
static uint32_t download_big (const uint8_t * image, uint32_t total)
{
   uint8_t frame[MBXSIZE];
   uint32_t first = ESC_MBXDSIZE - COE_HEADERSIZE;
   size_t len = build_download (frame, 0x8020, 0, true, image, total, first);
   uint32_t res = run (frame, len);
   if (res != 0) return res;
   uint32_t done = first;
   uint8_t toggle = 0;
   while (done < total)
   {
      uint32_t chunk = total - done;
      uint32_t room = ESC_MBXDSIZE - 3U;
      bool last = chunk <= room;
      if (!last) chunk = room;
      _COEsdo * req = (_COEsdo *)frame;
      memset (frame, 0, MBXSIZE);
      req->mbxheader.mbxtype = MBXCOE;
      req->coeheader.numberservice = htoes (COE_SDOREQUEST << 12);
      req->command = (uint8_t)(COE_COMMAND_DOWNLOADSEGREQ | toggle | (last ? COE_COMMAND_LASTSEGMENTBIT : 0));
      uint32_t len_field = chunk + 3U;
      if (chunk < 7U)
      {
         req->command |= (uint8_t)((7U - chunk) << 1);
         len_field = 10U;
      }
      req->mbxheader.length = htoes ((uint16_t)len_field);
      memcpy (&req->index, image + done, chunk);
      res = run (frame, MBXSIZE);
      if (res != 0) return res;
      done += chunk;
      toggle ^= COE_TOGGLEBIT;
   }
   return 0;
}

static void put16 (uint8_t * p, uint16_t v) { memcpy (p, &v, 2); }
static void put32 (uint8_t * p, uint32_t v) { memcpy (p, &v, 4); }

/* Complete-access image of 0x8000 from subindex 0: n (padded to 16), a, ro, c, pre. */
static uint32_t rec_image (uint8_t * img, uint16_t a, uint32_t ro, uint32_t c, uint16_t pre)
{
   img[0] = 4; img[1] = 0;
   put16 (img + 2, a); put32 (img + 4, ro); put32 (img + 8, c); put16 (img + 12, pre);
   return 14;
}

int main (void)
{
   static esc_cfg_t cfg;
   uint8_t img[256];
   uint32_t n;
   uint32_t res;

   for (int i = 0; i <= BIG_N; i++)
   {
      o8020[i] = (_objd){(uint16_t)i, i ? DTYPE_UNSIGNED32 : DTYPE_UNSIGNED8, i ? 32 : 8,
                         i ? ATYPE_RW : ATYPE_RO, "x", 0, i ? (void *)&big.v[i - 1] : (void *)&big.n};
   }
   big.n = BIG_N;

   cfg.pre_object_download_hook = pre_hook;
   cfg.post_object_download_hook = post_hook;
   cfg.abort_object_download_hook = abort_hook;
   cfg.pre_entry_download_hook = entry_hook;
   ESC_config (&cfg);
   ESCvar.MBXrun = 1;
   ESCvar.activembxsize = MBXSIZE;
   ESCvar.ALstatus = ESCpreop;

   printf ("1 single entry, expedited, in range\n");
   reset_counters ();
   { uint16_t v = 800; res = download_expedited (0x2000, 0, &v, 2); }
   CHECK (res == 0); CHECK (var_2000 == 800); CHECK (n_calls == 1); CHECK (n_post == 1); CHECK (n_abort == 0);
   CHECK (calls[0].index == 0x2000 && calls[0].sub == 0 && calls[0].value == 800 && calls[0].size == 2);
   CHECK ((calls[0].flags & COMPLETE_ACCESS_FLAG) == 0);

   printf ("2 single entry, too high\n");
   reset_counters ();
   { uint16_t v = 1001; res = download_expedited (0x2000, 0, &v, 2); }
   CHECK (res == ABORT_VALUE_TOO_HIGH); CHECK (var_2000 == 800); CHECK (n_post == 0); CHECK (n_abort == 1);
   CHECK (n_pre == 1);

   printf ("3 single entry, too low, normal (non-expedited) transfer\n");
   reset_counters ();
   { uint16_t v = 0; res = download (0x2000, 0, false, &v, 2); }
   CHECK (res == ABORT_VALUE_TOO_LOW); CHECK (var_2000 == 800); CHECK (n_post == 0); CHECK (n_abort == 1);

   printf ("4 complete access from subindex 0, all in range\n");
   reset_counters ();
   n = rec_image (img, 20, 99999, 60, 5);
   res = download (0x8000, 0, true, img, n);
   CHECK (res == 0); CHECK (rec.a == 20 && rec.c == 60 && rec.pre == 5); CHECK (rec.ro == 7); CHECK (rec.n == 4);
   CHECK (n_calls == 3); CHECK (n_post == 1); CHECK (n_abort == 0);
   CHECK (calls[0].sub == 1 && calls[0].value == 20 && calls[0].size == 2);
   CHECK (calls[1].sub == 3 && calls[1].value == 60 && calls[1].size == 4);
   CHECK (calls[2].sub == 4 && calls[2].value == 5 && calls[2].size == 2);
   CHECK (calls[0].index == 0x8000 && (calls[0].flags & COMPLETE_ACCESS_FLAG) != 0);

   printf ("5 complete access, a later entry out of range: nothing is written\n");
   reset_counters ();
   n = rec_image (img, 30, 0, 5000, 6);
   res = download (0x8000, 0, true, img, n);
   CHECK (res == ABORT_VALUE_TOO_HIGH); CHECK (rec.a == 20 && rec.c == 60 && rec.pre == 5);
   CHECK (n_post == 0); CHECK (n_abort == 1); CHECK (n_calls == 2);

   printf ("6 complete access from subindex 1, first entry too low\n");
   reset_counters ();
   n = rec_image (img, 0, 0, 70, 6);
   res = download (0x8000, 1, true, img + 2, n - 2);
   CHECK (res == ABORT_VALUE_TOO_LOW); CHECK (rec.a == 20 && rec.c == 60 && rec.pre == 5); CHECK (n_calls == 1);

   printf ("7 short complete access: entries that were not received are not checked\n");
   reset_counters ();
   n = rec_image (img, 40, 0, 5000, 0);
   res = download (0x8000, 0, true, img, 4);  /* subindex 0 and 'a' only */
   CHECK (res == 0); CHECK (rec.a == 40); CHECK (rec.c == 60 && rec.pre == 5); CHECK (n_calls == 1);

   printf ("8 an entry not writable in this state is neither checked nor written\n");
   reset_counters ();
   ESCvar.ALstatus = ESCop;
   n = rec_image (img, 41, 0, 61, 5000);
   res = download (0x8000, 0, true, img, n);
   CHECK (res == 0); CHECK (rec.a == 41 && rec.c == 61); CHECK (rec.pre == 5); CHECK (n_calls == 2);
   ESCvar.ALstatus = ESCpreop;

   printf ("9 sparse record: the hook gets the real subindex\n");
   reset_counters ();
   img[0] = 5; img[1] = 0; put16 (img + 2, 11); put16 (img + 4, 55);
   res = download (0x8010, 0, true, img, 6);
   CHECK (res == 0); CHECK (sparse.one == 11 && sparse.five == 55); CHECK (n_calls == 2);
   CHECK (calls[0].sub == 1 && calls[1].sub == 5);
   reset_counters ();
   { uint16_t v = 2000; res = download_expedited (0x8010, 5, &v, 2); }
   CHECK (res == ABORT_VALUE_TOO_HIGH); CHECK (sparse.five == 55); CHECK (calls[0].sub == 5);

   printf ("10 segmented complete access, all in range\n");
   reset_counters ();
   img[0] = BIG_N; img[1] = 0;
   for (int i = 0; i < BIG_N; i++) put32 (img + 2 + 4 * i, (uint32_t)(100 + i));
   n = 2 + 4 * BIG_N;
   CHECK ((n + COE_HEADERSIZE) > ESC_MBXDSIZE);  /* really segmented */
   res = download_big (img, n);
   CHECK (res == 0); CHECK (n_calls == BIG_N); CHECK (n_post == 1); CHECK (n_abort == 0);
   for (int i = 0; i < BIG_N; i++) CHECK (big.v[i] == (uint32_t)(100 + i));
   CHECK (calls[BIG_N - 1].sub == BIG_N && calls[BIG_N - 1].value == (uint32_t)(100 + BIG_N - 1));
   CHECK (ESCvar.segmented == 0);

   printf ("11 segmented complete access, last entry out of range: nothing is written\n");
   reset_counters ();
   for (int i = 0; i < BIG_N; i++) put32 (img + 2 + 4 * i, (uint32_t)(200 + i));
   put32 (img + 2 + 4 * (BIG_N - 1), 0);
   res = download_big (img, n);
   CHECK (res == ABORT_VALUE_TOO_LOW); CHECK (n_post == 0); CHECK (n_abort >= 1);
   for (int i = 0; i < BIG_N; i++) CHECK (big.v[i] == (uint32_t)(100 + i));
   CHECK (ESCvar.segmented == 0); CHECK (ESCvar.frags == 0); CHECK (ESCvar.fragsleft == 0);

   printf ("12 the stack still works after the aborted segmented transfer\n");
   reset_counters ();
   { uint16_t v = 123; res = download_expedited (0x2000, 0, &v, 2); }
   CHECK (res == 0); CHECK (var_2000 == 123);
   reset_counters ();
   for (int i = 0; i < BIG_N; i++) put32 (img + 2 + 4 * i, (uint32_t)(300 + i));
   res = download_big (img, n);
   CHECK (res == 0); CHECK (big.v[0] == 300 && big.v[BIG_N - 1] == (uint32_t)(300 + BIG_N - 1));

   printf ("13 without the hook, downloads are not checked\n");
   cfg.pre_entry_download_hook = NULL;
   ESC_config (&cfg);
   ESCvar.MBXrun = 1; ESCvar.activembxsize = MBXSIZE; ESCvar.ALstatus = ESCpreop;
   reset_counters ();
   { uint16_t v = 60000; res = download_expedited (0x2000, 0, &v, 2); }
   CHECK (res == 0); CHECK (var_2000 == 60000); CHECK (n_calls == 0);
   n = rec_image (img, 9000, 0, 9000, 9000);
   res = download (0x8000, 0, true, img, n);
   CHECK (res == 0); CHECK (rec.a == 9000 && rec.c == 9000 && rec.pre == 9000);

   /* The post-download hook runs after the write, so the stack cannot keep the old values: a
    * hook that refuses puts them back itself. What the stack owes it is the abort to the master,
    * in place of the normal response. */
   printf ("14 the post-download hook refuses a single entry, expedited\n");
   post_abort = ABORT_MAX_VAL_LESS_THAN_MIN_VAL;
   reset_counters ();
   { uint16_t v = 321; res = download_expedited (0x2000, 0, &v, 2); }
   CHECK (res == ABORT_MAX_VAL_LESS_THAN_MIN_VAL); CHECK (answers_queued () == 1);
   CHECK (buffers_left_claimed () == 0);
   CHECK (n_pre == 1); CHECK (n_post == 1); CHECK (var_2000 == 321);
   /* The abort hook is not called on this path: the post hook is the last one to run. */
   CHECK (n_abort == 0);

   printf ("15 the post-download hook refuses a single entry, normal transfer\n");
   reset_counters ();
   { uint16_t v = 322; res = download (0x2000, 0, false, &v, 2); }
   CHECK (res == ABORT_MAX_VAL_LESS_THAN_MIN_VAL); CHECK (answers_queued () == 1);
   CHECK (n_post == 1); CHECK (n_abort == 0); CHECK (var_2000 == 322);

   printf ("16 the post-download hook refuses a complete access\n");
   reset_counters ();
   n = rec_image (img, 50, 0, 70, 8);
   res = download (0x8000, 0, true, img, n);
   CHECK (res == ABORT_MAX_VAL_LESS_THAN_MIN_VAL); CHECK (answers_queued () == 1);
   CHECK (buffers_left_claimed () == 0);
   CHECK (n_pre == 1); CHECK (n_post == 1); CHECK (rec.a == 50 && rec.c == 70 && rec.pre == 8);
   /* Here the abort hook follows the post hook. */
   CHECK (n_abort == 1);

   printf ("17 the post-download hook refuses a segmented complete access\n");
   reset_counters ();
   img[0] = BIG_N; img[1] = 0;
   for (int i = 0; i < BIG_N; i++) put32 (img + 2 + 4 * i, (uint32_t)(400 + i));
   n = 2 + 4 * BIG_N;
   res = download_big (img, n);
   CHECK (res == ABORT_MAX_VAL_LESS_THAN_MIN_VAL); CHECK (answers_queued () == 1);
   CHECK (buffers_left_claimed () == 0);
   CHECK (n_pre == 1); CHECK (n_post == 1); CHECK (n_abort == 1);
   CHECK (big.v[0] == 400 && big.v[BIG_N - 1] == (uint32_t)(400 + BIG_N - 1));
   CHECK (ESCvar.segmented == 0); CHECK (ESCvar.frags == 0); CHECK (ESCvar.fragsleft == 0);

   printf ("18 the next download is accepted again\n");
   post_abort = 0;
   reset_counters ();
   { uint16_t v = 323; res = download_expedited (0x2000, 0, &v, 2); }
   CHECK (res == 0); CHECK (answers_queued () == 1); CHECK (var_2000 == 323);
   CHECK (n_post == 1); CHECK (n_abort == 0);
   reset_counters ();
   res = download_big (img, n);
   CHECK (res == 0); CHECK (n_post == 1); CHECK (n_abort == 0);

   printf ("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
   return failures ? 1 : 0;
}
