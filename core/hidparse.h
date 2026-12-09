/* HID report descriptor parser: flattens the Input items into a field table. Portable C89, no allocation. */
#ifndef HIDPARSE_H
#define HIDPARSE_H
#include "types.h"

#define HP_MAX_FIELDS  256
#define HP_NOFINGER    0xFF

struct hp_field {
    u16  upage, usage;
    u16  off;          /* bit offset from the start of the report, INCLUDING the report-ID byte when rid != 0 */
    u8   size;         /* bits, 1..32 */
    u8   rid;          /* report ID (0 = descriptor has no IDs) */
    u8   finger;       /* index of the enclosing Digitizer "Finger" logical collection, or HP_NOFINGER */
    u16  app_page, app_usage;   /* top-level (application) collection the field belongs to */
    long lmin, lmax;   /* logical range */
};

struct hp_layout {
    u16 n;
    struct hp_field f[HP_MAX_FIELDS];
};

/* Returns 0, or <0 when the descriptor is malformed or has more fields than HP_MAX_FIELDS. */
int hp_parse(const u8 *d, u16 len, struct hp_layout *L);

/* Extracts one field from a report (rpt includes the report-ID byte when the field's rid != 0). Sign-extended
 * when the logical minimum is negative. Returns 0 if the report is too short. */
long hp_get(const struct hp_field *f, const u8 *rpt, u16 rlen);
#endif
