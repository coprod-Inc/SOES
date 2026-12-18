/* Host test of object_visible_hook. Builds the real esc.c, esc_coe.c and ecat_slv.c, and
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
static uint16_t var_2000;
static uint16_t var_2001_a, var_2001_b;
static uint16_t filler;
static uint16_t in_6000, out_7000, out_7010;
static struct { uint8_t n; uint16_t a; uint32_t b; } rec;
#define BIG_N 20
static struct { uint8_t n; uint32_t v[BIG_N]; } big;
static struct { uint8_t n; uint16_t pdo[2]; } sm2 , sm3;

static const _objd o1600[] = {
   {0, DTYPE_UNSIGNED8, 8, ATYPE_RO, "n", 1, NULL},
   {1, DTYPE_UNSIGNED32, 32, ATYPE_RO, "m", 0x70000010, NULL},
};
static const _objd o1601[] = {
   {0, DTYPE_UNSIGNED8, 8, ATYPE_RO, "n", 1, NULL},
   {1, DTYPE_UNSIGNED32, 32, ATYPE_RO, "m", 0x70100010, NULL},
};
static const _objd o1A00[] = {
   {0, DTYPE_UNSIGNED8, 8, ATYPE_RO, "n", 1, NULL},
   {1, DTYPE_UNSIGNED32, 32, ATYPE_RO, "m", 0x60000010, NULL},
};
static const _objd o1C12[] = {
   {0, DTYPE_UNSIGNED8, 8, ATYPE_RWpre, "n", 2, &sm2.n},
   {1, DTYPE_UNSIGNED16, 16, ATYPE_RWpre, "1", 0x1600, &sm2.pdo[0]},
   {2, DTYPE_UNSIGNED16, 16, ATYPE_RWpre, "2", 0x1601, &sm2.pdo[1]},
};
static const _objd o1C13[] = {
   {0, DTYPE_UNSIGNED8, 8, ATYPE_RWpre, "n", 1, &sm3.n},
   {1, DTYPE_UNSIGNED16, 16, ATYPE_RWpre, "1", 0x1A00, &sm3.pdo[0]},
};
static const _objd o2000[] = { {0, DTYPE_UNSIGNED16, 16, ATYPE_RW, "var", 500, &var_2000} };
static const _objd o2001a[] = { {0, DTYPE_UNSIGNED16, 16, ATYPE_RW, "a", 0x1111, &var_2001_a} };
static const _objd o2001b[] = { {0, DTYPE_UNSIGNED16, 16, ATYPE_RW, "b", 0x2222, &var_2001_b} };
static const _objd ofill[] = { {0, DTYPE_UNSIGNED16, 16, ATYPE_RW, "fill", 0, &filler} };
static const _objd o6000[] = { {0, DTYPE_UNSIGNED16, 16, ATYPE_RO | ATYPE_TXPDO, "in", 0, &in_6000} };
static const _objd o7000[] = { {0, DTYPE_UNSIGNED16, 16, ATYPE_RW | ATYPE_RXPDO, "out", 0, &out_7000} };
static const _objd o7010[] = { {0, DTYPE_UNSIGNED16, 16, ATYPE_RW | ATYPE_RXPDO, "out", 0, &out_7010} };
static const _objd o8000[] = {
   {0, DTYPE_UNSIGNED8, 8, ATYPE_RO, "n", 2, &rec.n},
   {1, DTYPE_UNSIGNED16, 16, ATYPE_RW, "a", 10, &rec.a},
   {2, DTYPE_UNSIGNED32, 32, ATYPE_RW, "b", 20, &rec.b},
};
static _objd o8020[BIG_N + 1];

#define F(i) {0x3000 + (i), OTYPE_VAR, 0, 0, "fill", ofill}
#define F10(i) F (i), F (i + 1), F (i + 2), F (i + 3), F (i + 4), F (i + 5), F (i + 6), F (i + 7), F (i + 8), F (i + 9)
#define N_FILL 60
const _objectlist SDOobjects[] = {
   {0x1600, OTYPE_RECORD, 1, 0, "rx0", o1600},
   {0x1601, OTYPE_RECORD, 1, 0, "rx1", o1601},
   {0x1A00, OTYPE_RECORD, 1, 0, "tx0", o1A00},
   {0x1C12, OTYPE_ARRAY, 2, 0, "sm2", o1C12},
   {0x1C13, OTYPE_ARRAY, 1, 0, "sm3", o1C13},
   {0x2000, OTYPE_VAR, 0, 0, "var", o2000},
   {0x2001, OTYPE_VAR, 0, 0, "a", o2001a},
   {0x2001, OTYPE_VAR, 0, 0, "b", o2001b},
   F10 (0), F10 (10), F10 (20), F10 (30), F10 (40), F10 (50),
   {0x6000, OTYPE_VAR, 0, 0, "in", o6000},
   {0x7000, OTYPE_VAR, 0, 0, "out0", o7000},
   {0x7010, OTYPE_VAR, 0, 0, "out1", o7010},
   {0x8000, OTYPE_RECORD, 2, 0, "rec", o8000},
   {0x8020, OTYPE_RECORD, BIG_N, 0, "big", o8020},
   {0xffff, 0xffff, 0xff, 0xff, NULL, NULL},
};
#define N_ROWS ((int)(sizeof (SDOobjects) / sizeof (SDOobjects[0])) - 1)
#define ROW_2001_A 6
#define ROW_2001_B 7
#define ROW_FILL 8

/* ---- Hooks ----------------------------------------------------------------------------------- */
static bool hidden[256];
static int n_visible_calls, n_pre, n_post, n_abort;

static int visible_hook (const _objectlist * obj)
{
   n_visible_calls++;
   return !hidden[obj - SDOobjects];
}
static uint32_t pre_hook (uint16_t i, uint8_t s, void * d, size_t z, uint16_t f)
{ (void)i; (void)s; (void)d; (void)z; (void)f; n_pre++; return 0; }
static uint32_t post_hook (uint16_t i, uint8_t s, uint16_t f)
{ (void)i; (void)s; (void)f; n_post++; return 0; }
static void abort_hook (uint16_t i, uint8_t s, uint16_t f)
{ (void)i; (void)s; (void)f; n_abort++; }

static int row_of (uint16_t index)
{
   for (int n = 0; n < N_ROWS; n++) if (SDOobjects[n].index == index) return n;
   return -1;
}
static void show_all (void) { memset (hidden, 0, sizeof (hidden)); hidden[ROW_2001_B] = true; }
static void hide (uint16_t index) { hidden[row_of (index)] = true; }

/* ---- Mailbox driver -------------------------------------------------------------------------- */
static int failures;
#define CHECK(cond) do { if (!(cond)) { failures++; printf ("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static void reset_counters (void) { n_visible_calls = n_pre = n_post = n_abort = 0; }

static void clear_out (void)
{
   for (int i = 1; i < MBXBUFFERS; i++) MBXcontrol[i].state = MBXstate_idle;
   ESCvar.mbxoutpost = 0;
}

static uint8_t * answer (void)
{
   for (int i = 1; i < MBXBUFFERS; i++)
   {
      if (MBXcontrol[i].state == MBXstate_outreq) return &MBX[i * ESC_MBXSIZE];
   }
   return NULL;
}

/* Post a request and run the CoE handler. Returns the answer, NULL when none was queued. */
static uint8_t * run (const uint8_t * frame, size_t len)
{
   clear_out ();
   memset (MBX, 0, MBXSIZE);
   memcpy (MBX, frame, len);
   MBXcontrol[0].state = MBXstate_inclaim;
   ESC_coeprocess ();
   return answer ();
}

/* Abort code of an SDO answer, 0 for a normal response, 0xFFFFFFFF when there is none. */
static uint32_t sdo_result (const uint8_t * ans)
{
   const _COEsdo * res = (const _COEsdo *)ans;
   if (ans == NULL) return 0xFFFFFFFFu;
   return (res->command == COE_COMMAND_SDOABORT) ? etohl (res->size) : 0;
}

static uint32_t upload (uint16_t index, uint8_t sub, bool ca, uint8_t * out, uint32_t * size)
{
   uint8_t frame[MBXSIZE];
   _COEsdo * req = (_COEsdo *)frame;
   memset (frame, 0, MBXSIZE);
   req->mbxheader.mbxtype = MBXCOE;
   req->mbxheader.length = htoes (COE_HEADERSIZE);
   req->coeheader.numberservice = htoes (COE_SDOREQUEST << 12);
   req->command = (uint8_t)(COE_COMMAND_UPLOADREQUEST | (ca ? COE_COMPLETEACCESS : 0));
   req->index = htoes (index);
   req->subindex = sub;
   const uint8_t * ans = run (frame, sizeof (_COEsdo));
   uint32_t res = sdo_result (ans);
   if (res == 0 && out != NULL)
   {
      const _COEsdo * r = (const _COEsdo *)ans;
      if (r->command & COE_EXPEDITED_INDICATOR)
      {
         *size = 4U - ((r->command >> 2) & 3U);
         memcpy (out, &r->size, *size);
      }
      else
      {
         *size = etohl (r->size);
         memcpy (out, ans + sizeof (_COEsdo), *size);
      }
   }
   return res;
}

static uint32_t upload16 (uint16_t index, uint8_t sub, uint16_t * value)
{
   uint8_t buf[MBXSIZE] = {0};
   uint32_t size = 0;
   uint32_t res = upload (index, sub, false, buf, &size);
   if (res == 0) { CHECK (size == 2); memcpy (value, buf, 2); }
   return res;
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
   return sdo_result (run (frame, sizeof (_COEsdo)));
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

static uint32_t download_ca (uint16_t index, const void * data, uint32_t n)
{
   uint8_t frame[MBXSIZE];
   size_t len = build_download (frame, index, 0, true, data, n, n);
   return sdo_result (run (frame, len));
}

/* Complete access of the big record in segments. When hide_after_first is set the object is
 * hidden once the first request has been accepted. Returns the answer to the last request. */
static uint32_t download_big (const uint8_t * image, uint32_t total, bool hide_after_first)
{
   uint8_t frame[MBXSIZE];
   uint32_t first = ESC_MBXDSIZE - COE_HEADERSIZE;
   size_t len = build_download (frame, 0x8020, 0, true, image, total, first);
   uint32_t res = sdo_result (run (frame, len));
   if (res != 0) return res;
   if (hide_after_first) hide (0x8020);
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
      res = sdo_result (run (frame, MBXSIZE));
      if (res != 0) return res;
      done += chunk;
      toggle ^= COE_TOGGLEBIT;
   }
   return 0;
}

/* ---- SDO Information ------------------------------------------------------------------------- */
#define PER_FRAGMENT 25   /* indexes in one fragment with a 64 byte mailbox */

typedef struct { uint16_t idx[256]; int count; int fragments; int sizes[16]; bool flags_ok; } odlist_t;

/* Request the OD list (list type 1) and collect every fragment of the answer. */
static void get_odlist (odlist_t * list)
{
   uint8_t frame[MBXSIZE];
   _COEobjdesc * req = (_COEobjdesc *)frame;
   memset (list, 0, sizeof (*list));
   list->flags_ok = true;
   memset (frame, 0, MBXSIZE);
   req->mbxheader.mbxtype = MBXCOE;
   req->mbxheader.length = htoes (8);
   req->coeheader.numberservice = htoes (COE_SDOINFORMATION << 12);
   req->infoheader.opcode = 0x01;
   req->index = htoes (0x01);
   const uint8_t * ans = run (frame, 16);
   bool first = true;
   while (ans != NULL && list->fragments < 16)
   {
      const _COEobjdesc * res = (const _COEobjdesc *)ans;
      int n;
      const uint8_t * p;
      if (res->infoheader.opcode != COE_GETODLISTRESPONSE) { list->flags_ok = false; break; }
      if (first)
      {
         if (etohs (res->index) != 0x01) list->flags_ok = false;
         n = (etohs (res->mbxheader.length) - 8) / 2;
         p = (const uint8_t *)&res->datatype;
      }
      else
      {
         n = (etohs (res->mbxheader.length) - 6) / 2;
         p = (const uint8_t *)&res->index;
      }
      for (int i = 0; i < n && list->count < 256; i++)
      {
         uint16_t v;
         memcpy (&v, p + 2 * i, 2);
         list->idx[list->count++] = etohs (v);
      }
      list->sizes[list->fragments++] = n;
      /* the fragment counter counts down to 0 and "incomplete" is set on all but the last */
      bool more = (ESCvar.xoe == (MBXCOE + MBXODL));
      if ((res->infoheader.incomplete != 0) != more) list->flags_ok = false;
      if (!more && etohs (res->infoheader.fragmentsleft) != 0) list->flags_ok = false;
      if (more && etohs (res->infoheader.fragmentsleft) == 0) list->flags_ok = false;
      if (!more) break;
      first = false;
      clear_out ();
      ESC_coeprocess ();
      ans = answer ();
   }
}

/* Number of objects reported by the "number of objects" request (list type 0). */
static int get_odcount (void)
{
   uint8_t frame[MBXSIZE];
   _COEobjdesc * req = (_COEobjdesc *)frame;
   memset (frame, 0, MBXSIZE);
   req->mbxheader.mbxtype = MBXCOE;
   req->mbxheader.length = htoes (8);
   req->coeheader.numberservice = htoes (COE_SDOINFORMATION << 12);
   req->infoheader.opcode = 0x01;
   req->index = htoes (0x00);
   const uint8_t * ans = run (frame, 16);
   if (ans == NULL) return -1;
   return etohs (((const _COEobjdesc *)ans)->datatype);
}

/* 0 for a description, else the abort code of the SDO Info error. */
static uint32_t info_result (const uint8_t * ans, uint8_t expected_opcode)
{
   const _COEobjdesc * res = (const _COEobjdesc *)ans;
   uint32_t code;
   if (ans == NULL) return 0xFFFFFFFFu;
   if (res->infoheader.opcode == expected_opcode) return 0;
   if (res->infoheader.opcode != COE_INFOERROR) return 0xFFFFFFFEu;
   memcpy (&code, &res->index, 4);
   return etohl (code);
}

static uint32_t get_object_description (uint16_t index)
{
   uint8_t frame[MBXSIZE];
   _COEobjdesc * req = (_COEobjdesc *)frame;
   memset (frame, 0, MBXSIZE);
   req->mbxheader.mbxtype = MBXCOE;
   req->mbxheader.length = htoes (8);
   req->coeheader.numberservice = htoes (COE_SDOINFORMATION << 12);
   req->infoheader.opcode = 0x03;
   req->index = htoes (index);
   return info_result (run (frame, 16), COE_GETODRESPONSE);
}

static uint32_t get_entry_description (uint16_t index, uint8_t sub)
{
   uint8_t frame[MBXSIZE];
   _COEentdesc * req = (_COEentdesc *)frame;
   memset (frame, 0, MBXSIZE);
   req->mbxheader.mbxtype = MBXCOE;
   req->mbxheader.length = htoes (10);
   req->coeheader.numberservice = htoes (COE_SDOINFORMATION << 12);
   req->infoheader.opcode = 0x05;
   req->index = htoes (index);
   req->subindex = sub;
   req->valueinfo = 0;
   return info_result (run (frame, 16), COE_ENTRYDESCRIPTIONRESPONSE);
}

/* The list must hold exactly the visible rows, in table order. */
static void check_list_matches_table (const odlist_t * list)
{
   int k = 0;
   for (int n = 0; n < N_ROWS; n++)
   {
      if (hidden[n]) continue;
      if (k >= list->count || list->idx[k] != SDOobjects[n].index)
      {
         failures++;
         printf ("  FAIL list entry %d: expected 0x%04X\n", k, SDOobjects[n].index);
         return;
      }
      k++;
   }
   CHECK (k == list->count);
}

static int visible_rows (void)
{
   int k = 0;
   for (int n = 0; n < N_ROWS; n++) if (!hidden[n]) k++;
   return k;
}

static void restart (esc_cfg_t * cfg)
{
   ESC_config (cfg);
   ESCvar.MBXrun = 1; ESCvar.activembxsize = MBXSIZE; ESCvar.ALstatus = ESCpreop;
   ESCvar.activemb0 = &ESCvar.mb[0]; ESCvar.activemb1 = &ESCvar.mb[1];
   ESCvar.xoe = 0; ESCvar.segmented = 0; ESCvar.frags = 0; ESCvar.fragsleft = 0;
   MBXcontrol[0].state = MBXstate_idle;
   clear_out ();
}

int main (void)
{
   odlist_t list;
   uint16_t v16;
   uint32_t res, size;
   uint8_t buf[MBXSIZE], img[2 + 4 * BIG_N];
   int nmap;

   o8020[0] = (_objd){0, DTYPE_UNSIGNED8, 8, ATYPE_RO, "n", BIG_N, &big.n};
   for (int i = 1; i <= BIG_N; i++)
   {
      o8020[i] = (_objd){(uint16_t)i, DTYPE_UNSIGNED32, 32, ATYPE_RW, "v", 0, &big.v[i - 1]};
   }

   static esc_cfg_t cfg;
   cfg.pre_object_download_hook = pre_hook;
   cfg.post_object_download_hook = post_hook;
   cfg.abort_object_download_hook = abort_hook;
   restart (&cfg);
   COE_initDefaultValues ();

   printf ("01 without the hook every row is an object\n");
   memset (hidden, 0, sizeof (hidden));
   CHECK (get_odcount () == N_ROWS);
   get_odlist (&list);
   CHECK (list.count == N_ROWS); CHECK (list.flags_ok); check_list_matches_table (&list);
   CHECK (list.fragments == 3); CHECK (list.sizes[0] == PER_FRAGMENT && list.sizes[1] == PER_FRAGMENT);
   CHECK (upload16 (0x2000, 0, &v16) == 0 && v16 == 500);
   /* two rows share 0x2001: the first one is the object */
   CHECK (upload16 (0x2001, 0, &v16) == 0 && v16 == 0x1111);
   CHECK (n_visible_calls == 0);

   printf ("02 an index that is not in the list, and the end marker, are no objects\n");
   CHECK (upload16 (0x2002, 0, &v16) == ABORT_NOOBJECT);
   CHECK (upload16 (0xFFFF, 0, &v16) == ABORT_NOOBJECT);
   CHECK (get_object_description (0xFFFF) == ABORT_NOOBJECT);
   v16 = 1; CHECK (download_expedited (0xFFFF, 0, &v16, 2) == ABORT_NOOBJECT);

   printf ("03 with the hook showing everything the answers are the same\n");
   cfg.object_visible_hook = visible_hook;
   restart (&cfg);
   show_all ();
   reset_counters ();
   CHECK (get_odcount () == N_ROWS - 1);
   get_odlist (&list);
   CHECK (list.count == N_ROWS - 1); CHECK (list.flags_ok); check_list_matches_table (&list);
   CHECK (n_visible_calls > 0);
   CHECK (upload16 (0x2000, 0, &v16) == 0 && v16 == 500);
   CHECK (get_object_description (0x8000) == 0);
   CHECK (get_entry_description (0x8000, 2) == 0);

   printf ("04 a hidden object cannot be read\n");
   hide (0x2000); hide (0x8000);
   CHECK (upload16 (0x2000, 0, &v16) == ABORT_NOOBJECT);
   CHECK (upload16 (0x8000, 1, &v16) == ABORT_NOOBJECT);
   CHECK (upload (0x8000, 0, true, buf, &size) == ABORT_NOOBJECT);
   CHECK (upload16 (0x7000, 0, &v16) == 0);

   printf ("05 a hidden object cannot be written and its hooks do not run\n");
   reset_counters ();
   v16 = 77; res = download_expedited (0x2000, 0, &v16, 2);
   CHECK (res == ABORT_NOOBJECT); CHECK (var_2000 == 500);
   v16 = 78; res = download_expedited (0x8000, 1, &v16, 2);
   CHECK (res == ABORT_NOOBJECT); CHECK (rec.a == 10);
   { uint8_t ca[8] = {2, 0, 99, 0, 98, 0, 0, 0}; res = download_ca (0x8000, ca, sizeof (ca)); }
   CHECK (res == ABORT_NOOBJECT); CHECK (rec.a == 10 && rec.b == 20);
   CHECK (n_pre == 0 && n_post == 0);

   printf ("06 a hidden object has no description\n");
   CHECK (get_object_description (0x2000) == ABORT_NOOBJECT);
   CHECK (get_object_description (0x8000) == ABORT_NOOBJECT);
   CHECK (get_entry_description (0x8000, 1) == ABORT_NOOBJECT);
   CHECK (get_entry_description (0x2000, 0) == ABORT_NOOBJECT);
   CHECK (get_object_description (0x7000) == 0);

   printf ("07 shown again, the object is back with the value it had\n");
   show_all ();
   CHECK (upload16 (0x2000, 0, &v16) == 0 && v16 == 500);
   v16 = 501; CHECK (download_expedited (0x2000, 0, &v16, 2) == 0); CHECK (var_2000 == 501);
   { uint8_t ca[8] = {2, 0, 99, 0, 98, 0, 0, 0}; res = download_ca (0x8000, ca, sizeof (ca)); }
   CHECK (res == 0); CHECK (rec.a == 99 && rec.b == 98);

   printf ("08 OD list: hidden rows at the start, across a fragment border and at the end\n");
   show_all ();
   hide (0x1600); hide (0x1601);
   for (int i = 10; i < 22; i++) hidden[ROW_FILL + i] = true;   /* spans list entries 15..26 */
   hide (0x8020);
   CHECK (get_odcount () == visible_rows ());
   get_odlist (&list);
   CHECK (list.count == visible_rows ()); CHECK (list.flags_ok); check_list_matches_table (&list);
   CHECK (list.fragments == 3);
   CHECK (list.sizes[0] == PER_FRAGMENT && list.sizes[1] == PER_FRAGMENT);
   CHECK (list.sizes[2] == visible_rows () - 2 * PER_FRAGMENT);

   printf ("09 OD list: the visible objects fill the fragments exactly\n");
   show_all ();
   for (int i = 0; visible_rows () > 2 * PER_FRAGMENT; i++) hidden[ROW_FILL + 2 * i] = true;
   CHECK (visible_rows () == 2 * PER_FRAGMENT);
   get_odlist (&list);
   CHECK (list.count == 2 * PER_FRAGMENT); CHECK (list.flags_ok); check_list_matches_table (&list);
   CHECK (list.fragments == 2);

   printf ("10 OD list: one object more than a fragment holds\n");
   show_all ();
   for (int i = 0; visible_rows () > PER_FRAGMENT + 1; i++) hidden[ROW_FILL + i] = true;
   get_odlist (&list);
   CHECK (list.count == PER_FRAGMENT + 1); CHECK (list.flags_ok); check_list_matches_table (&list);
   CHECK (list.fragments == 2 && list.sizes[1] == 1);

   printf ("11 OD list: few objects, one fragment\n");
   for (int i = 0; i < N_FILL; i++) hidden[ROW_FILL + i] = true;
   CHECK (get_odcount () == visible_rows ());
   get_odlist (&list);
   CHECK (list.count == visible_rows ()); CHECK (list.flags_ok); check_list_matches_table (&list);
   CHECK (list.fragments == 1);
   CHECK (ESCvar.xoe == 0);

   printf ("12 OD list: every object hidden\n");
   memset (hidden, 1, sizeof (hidden));
   CHECK (get_odcount () == 0);
   get_odlist (&list);
   CHECK (list.count == 0); CHECK (list.flags_ok); CHECK (list.fragments == 1);
   CHECK (ESCvar.xoe == 0);
   show_all ();
   CHECK (upload16 (0x2000, 0, &v16) == 0);

   printf ("13 rows with the same index: the visible one is the object\n");
   show_all ();
   CHECK (upload16 (0x2001, 0, &v16) == 0 && v16 == 0x1111);
   hidden[ROW_2001_A] = true; hidden[ROW_2001_B] = false;
   CHECK (upload16 (0x2001, 0, &v16) == 0 && v16 == 0x2222);
   v16 = 0x3333; CHECK (download_expedited (0x2001, 0, &v16, 2) == 0);
   CHECK (var_2001_b == 0x3333 && var_2001_a == 0x1111);
   get_odlist (&list);
   { int seen = 0; for (int i = 0; i < list.count; i++) if (list.idx[i] == 0x2001) seen++; CHECK (seen == 1); }
   hidden[ROW_2001_B] = true;
   CHECK (upload16 (0x2001, 0, &v16) == ABORT_NOOBJECT);
   /* the object after the hidden rows is still found */
   CHECK (upload16 (0x3000, 0, &v16) == 0);

   printf ("14 process data size and mappings\n");
   show_all ();
   nmap = 0;
   CHECK (sizeOfPDO (RX_PDO_OBJIDX, &nmap, SMmap2, MAX_MAPPINGS_SM2) == 4); CHECK (nmap == 2);
   CHECK (sizeOfPDO (TX_PDO_OBJIDX, &nmap, SMmap3, MAX_MAPPINGS_SM3) == 2); CHECK (nmap == 1);
   CHECK (SMmap2[1].obj == &o7010[0]);
   /* an assigned PDO that is hidden adds nothing, like one that is not in the list */
   hide (0x1601);
   CHECK (sizeOfPDO (RX_PDO_OBJIDX, &nmap, SMmap2, MAX_MAPPINGS_SM2) == 2); CHECK (nmap == 1);
   CHECK (SMmap2[0].obj == &o7000[0]);
   /* a PDO that maps a hidden object is an invalid mapping */
   show_all ();
   hide (0x7010);
   CHECK (sizeOfPDO (RX_PDO_OBJIDX, &nmap, SMmap2, MAX_MAPPINGS_SM2) == 0); CHECK (nmap == -1);
   /* a hidden assignment object: no process data */
   show_all ();
   hide (0x1C13);
   CHECK (sizeOfPDO (TX_PDO_OBJIDX, &nmap, SMmap3, MAX_MAPPINGS_SM3) == 0);
   CHECK (COE_maxSub (0x1C13) == 0);
   show_all ();
   CHECK (COE_maxSub (0x1C13) == 1);

   printf ("15 an object hidden during a segmented download is not written\n");
   show_all ();
   reset_counters ();
   img[0] = BIG_N; img[1] = 0;
   for (int i = 0; i < BIG_N; i++) { uint32_t v = (uint32_t)(100 + i); memcpy (img + 2 + 4 * i, &v, 4); }
   res = download_big (img, sizeof (img), false);
   CHECK (res == 0); CHECK (big.v[0] == 100 && big.v[BIG_N - 1] == (uint32_t)(100 + BIG_N - 1));
   for (int i = 0; i < BIG_N; i++) { uint32_t v = (uint32_t)(200 + i); memcpy (img + 2 + 4 * i, &v, 4); }
   res = download_big (img, sizeof (img), true);
   CHECK (res == ABORT_NOOBJECT);
   CHECK (big.v[0] == 100 && big.v[BIG_N - 1] == (uint32_t)(100 + BIG_N - 1));
   CHECK (ESCvar.segmented == 0); CHECK (ESCvar.frags == 0); CHECK (ESCvar.fragsleft == 0);
   CHECK (n_abort == 1); CHECK (n_post == 1);
   { int claimed = 0; for (int i = 1; i < MBXBUFFERS; i++) if (MBXcontrol[i].state == MBXstate_outclaim) claimed++; CHECK (claimed == 0); }
   show_all ();
   CHECK (upload16 (0x2000, 0, &v16) == 0);

   printf ("16 hidden objects still get their default values\n");
   var_2000 = 1; rec.a = 1;
   hide (0x2000); hide (0x8000);
   COE_initDefaultValues ();
   CHECK (var_2000 == 500); CHECK (rec.a == 10);

   printf ("17 without the hook again, every row is an object\n");
   cfg.object_visible_hook = NULL;
   restart (&cfg);
   reset_counters ();
   CHECK (get_odcount () == N_ROWS);
   CHECK (upload16 (0x2000, 0, &v16) == 0 && v16 == 500);
   CHECK (n_visible_calls == 0);

   printf ("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
   return failures ? 1 : 0;
}
