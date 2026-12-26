// Climate models: one row per model says where the fields are in the frame, one engine packs and unpacks all of them.
// What does not fit a row is in fix_in() / fix_out(). Sources of the parameters, how each model was checked: docs/IR_AC.md
#include <string.h>
#include "ir_ac.h"
#include "ir_proto.h"

typedef struct { uint8_t at, mask; } fld_t; // byte of the frame, bits in it; mask 0 = the frame has no such field
#define NO 0xff                             // code: not available

enum { // checksum
    S_NONE,
    S_ADD, S_SUB, S_XOR, // init, then the bytes; one sum per block, ends = positions of the sums
    S_SUBREV,            // S_SUB of bytes with the bits in reverse order
    S_INV,               // each byte is followed by its inverse, starting at "from"
    S_HALF,              // the second half is the inverse of the first
    S_NIBBLE,            // Gree: 4 bits per block of 8 bytes
    S_BITS,              // Samsung: number of ones per block of 7 bytes
    S_LG,                // sum of the 4-bit digits
};
enum { // flags
    F_BETA = 1,    // no reference frame of a real unit
    F_HALF = 2,    // the temperature counts half degrees
    F_DOWN = 4,    // the temperature counts downwards
    F_STRICT = 8,  // unknown fan or temperature code = not a state
    F_LOWEST = 16, // fan only: there is no automatic speed, the lowest is sent
    F_SWING4 = 32, // one field with the codes v, h, off, both
};
enum { X_NONE, X_COOLIX, X_MIDEA, X_GREE, X_KELVINATOR, X_SAMSUNG, X_LG, X_FUJITSU, X_MITSUBISHI, X_HEAVY88, X_HAIER, X_HAIER160, X_HAIER176,
       X_HITACHI, X_HITACHI2, X_DAIKIN2, X_MITSUBISHI112, X_TCL };

typedef struct {
    const char *name, *proto;     // proto NULL = name
    const char *head;             // start of a frame, the rest is 0
    const char *off;              // whole frame for "off", NULL = the power field
    const char *ends;             // S_ADD ...
    uint8_t len, headlen, sig;    // sig: bytes of head that must be there
    uint8_t offlen, sum, from, init, flags, fix;
    fld_t power; uint8_t on, stop;
    fld_t mode; uint8_t modes[5]; // auto cool heat dry fan
    fld_t temp, half; int8_t t0;  // code = temperature - t0
    uint8_t tmin, tmax;
    fld_t fan; uint8_t fans[8];   // auto quiet low mid_low mid mid_high high turbo
    fld_t v; uint8_t von, voff;   // other values of the field: a fixed position
    fld_t h; uint8_t hon, hoff;
    uint8_t tfix, tcode, ffix, fcode; // modes (bits) in which temperature / fan cannot be set: this code is sent
} model_t;

#define N NO
#define HEAD(s, n) .head = s, .headlen = sizeof(s) - 1, .sig = n
#define OFF(s) .off = s, .offlen = sizeof(s) - 1
#define ENDS(kind, first, start, at) .sum = kind, .from = first, .init = start, .ends = at
#define M(m) (1 << IR_AC_##m)
#define DAIKIN_MODES {0, 3, 4, 2, 6}
#define DAIKIN_FANS {10, 11, 3, 4, 5, 6, 7, N}
#define LG_ROW .flags = F_STRICT, .len = 4, HEAD("\x88", 1), OFF("\x88\xC0\x05\x10"), .sum = S_LG, .fix = X_LG, .power = {1, 0xF8}, .stop = 0x18, \
    .mode = {1, 0x07}, .modes = {3, 0, 4, 1, 2}, .temp = {2, 0xF0}, .t0 = 15, .tmin = 16, .tmax = 30, .fan = {2, 0x0F}
#define TCL_ROW .len = 14, ENDS(S_ADD, 0, 0, "\x0D"), .power = {5, 0x04}, .on = 1, .mode = {6, 0x0F}, .modes = {8, 3, 1, 2, 7}, .flags = F_DOWN, \
    .temp = {7, 0x0F}, .half = {12, 0x20}, .t0 = 31, .tmin = 16, .tmax = 31, .fan = {8, 0x07}, .fans = {0, 1, 2, N, 3, N, 5, N}, \
    .v = {8, 0x38}, .von = 7, .h = {12, 0x08}, .hon = 1
#define FUJITSU_ROW .fix = X_FUJITSU, .power = {8, 0x01}, .on = 1, .stop = NO, .mode = {9, 0x07}, .modes = {0, 1, 4, 2, 3}, .tmin = 16, .tmax = 30, \
    .fan = {10, 0x07}, .fans = {0, 4, 3, N, 2, N, 1, N}, .v = {10, 0x10}, .von = 1
#define HAIER_ROW .power = {4, 0x40}, .on = 1, .mode = {7, 0xE0}, .modes = {0, 1, 4, 2, 6}, .temp = {1, 0xF0}, .t0 = 16, .tmin = 16, .tmax = 30, \
    .fan = {5, 0xE0}, .fans = {5, N, 3, N, 2, N, 1, N}, .v = {1, 0x0F}, .von = 12
#define HITACHI_ROW .sum = S_INV, .from = 3, .fix = X_HITACHI2, .flags = F_LOWEST, .power = {27, 0x10}, .on = 1, .mode = {25, 0x0F}, .modes = {N, 3, 6, 5, 1}, \
    .temp = {13, 0xFC}, .tmin = 16, .tmax = 32, .fan = {25, 0xF0}, .fans = {5, 1, 2, N, 3, N, 4, 6}, .tfix = M(FAN), .tcode = 27, .ffix = M(DRY), .fcode = 5

// Of two rows with the same protocol the more common one is first: that is the order of the suggestions
static const model_t MODELS[] = {
    {"Coolix", .len = 3, HEAD("\xB2\x1F", 1), OFF("\xB2\x7B\xE0"), .flags = F_STRICT, .fix = X_COOLIX,
     .mode = {2, 0x0C}, .modes = {2, 0, 3, 1, 1}, .temp = {2, 0xF0}, .t0 = 17, .tmin = 17, .tmax = 30,
     .fan = {1, 0xE0}, .fans = {5, N, 4, N, 2, N, 1, N}, .tfix = M(FAN), .tcode = 14},
    {"Midea", .len = 6, HEAD("\xA1\x00\x40\xFF\xFF", 1), ENDS(S_SUBREV, 0, 0, "\x05"), .fix = X_MIDEA, .power = {1, 0x80}, .on = 1,
     .mode = {1, 0x07}, .modes = {2, 0, 3, 1, 4}, .temp = {2, 0x1F}, .t0 = 17, .tmin = 17, .tmax = 30, .fan = {1, 0x18}, .fans = {0, N, 1, N, 2, N, 3, N}},
    {"Gree", .len = 8, HEAD("\0\0\x20\x50\0\x20", 0), .sum = S_NIBBLE, .fix = X_GREE, .power = {0, 0x08}, .on = 1,
     .mode = {0, 0x07}, .modes = {0, 1, 4, 2, 3}, .temp = {1, 0x0F}, .t0 = 16, .tmin = 16, .tmax = 30, .fan = {0, 0x30}, .fans = {0, N, 1, N, 2, N, 3, N},
     .v = {4, 0x0F}, .von = 1, .h = {4, 0x70}, .hon = 1, .tfix = M(AUTO), .tcode = 9, .ffix = M(DRY), .fcode = 1},
    {"Kelvinator", "GreeYap1f", .len = 16, HEAD("\0\0\0\x50\0\0\0\0\0\0\0\x70", 0), .sum = S_NIBBLE, .fix = X_KELVINATOR, .flags = F_BETA, .power = {0, 0x08}, .on = 1,
     .mode = {0, 0x07}, .modes = {0, 1, 4, 2, 3}, .temp = {1, 0x0F}, .t0 = 16, .tmin = 16, .tmax = 30, .fan = {14, 0x70}, .fans = {0, N, 1, 2, 3, 4, 5, N},
     .v = {4, 0x0F}, .von = 1, .h = {4, 0x10}, .hon = 1, .tfix = M(AUTO) | M(DRY), .tcode = 9},
    {"Daikin", "DaikinAc", .len = 35, HEAD("\x11\xDA\x27\0\xC5\0\0\0\x11\xDA\x27\0\x42\0\0\0\x11\xDA\x27\0\0\x08\0\0\0\0\0\x06\x60\0\0\xC0", 3), ENDS(S_ADD, 0, 0, "\x07\x0F\x22"),
     .flags = F_HALF, .power = {21, 0x01}, .on = 1, .mode = {21, 0x70}, .modes = DAIKIN_MODES, .temp = {22, 0xFF}, .tmin = 10, .tmax = 32,
     .fan = {24, 0xF0}, .fans = DAIKIN_FANS, .v = {24, 0x0F}, .von = 15, .h = {25, 0x0F}, .hon = 15},
    {"DaikinArc", .len = 39, HEAD("\x11\xDA\x27\0\x01\0\x40\x70\x08\x0C\x80\x04\xB0\x16\x24\0\0\0\0\0\x11\xDA\x27\0\0\x08\0\0\0\0\0\x06\x60\0\0\xC1\x80\x60", 5), ENDS(S_ADD, 0, 0, "\x13\x26"),
     .fix = X_DAIKIN2, .power = {25, 0x01}, .on = 1, .mode = {25, 0x70}, .modes = DAIKIN_MODES, .temp = {26, 0x7E}, .tmin = 18, .tmax = 32,
     .fan = {28, 0xF0}, .fans = DAIKIN_FANS, .v = {18, 0x0F}, .von = 15, .voff = 14, .h = {17, 0xFF}, .hon = 0xBE, .hoff = 0xBF},
    {"Daikin152", .len = 19, HEAD("\x11\xDA\x27\0\0\0\0\0\0\0\0\0\0\0\0\xC5", 3), ENDS(S_ADD, 0, 0, "\x12"), .power = {5, 0x01}, .on = 1, .mode = {5, 0x70}, .modes = DAIKIN_MODES,
     .temp = {6, 0xFE}, .tmin = 18, .tmax = 32, .fan = {8, 0xF0}, .fans = DAIKIN_FANS, .v = {8, 0x0F}, .von = 15, .tfix = M(FAN), .tcode = 0x60},
    {"Daikin216", .len = 27, HEAD("\x11\xDA\x27\xF0\0\0\0\0\x11\xDA\x27\0\0\0\0\0\0\0\0\0\0\0\0\xC0", 3), ENDS(S_ADD, 0, 0, "\x07\x1A"), .power = {13, 0x01}, .on = 1,
     .mode = {13, 0x70}, .modes = DAIKIN_MODES, .temp = {14, 0x7E}, .tmin = 10, .tmax = 32, .fan = {16, 0xF0}, .fans = DAIKIN_FANS,
     .v = {16, 0x0F}, .von = 15, .h = {17, 0x0F}, .hon = 15},
    {"Daikin312", .len = 39, HEAD("\x11\xDA\x27\0\x02\0\x40\0\0\0\0\0\x01\0\0\0\0\0\0\0\x11\xDA\x27\0\0\x08\0\0\0\0\0\x06\x60\0\0\xC5\0\x08", 5), ENDS(S_ADD, 0, 0, "\x13\x26"),
     .fix = X_DAIKIN2, .flags = F_HALF, .power = {25, 0x01}, .on = 1, .mode = {25, 0x70}, .modes = DAIKIN_MODES, .temp = {26, 0x7F}, .tmin = 18, .tmax = 32,
     .fan = {28, 0xF0}, .fans = DAIKIN_FANS, .v = {28, 0x0F}, .von = 15, .h = {29, 0x0F}, .hon = 15},
    {"Mitsubishi", .len = 18, HEAD("\x23\xCB\x26\x01", 4), ENDS(S_ADD, 0, 0, "\x11"), .fix = X_MITSUBISHI, .power = {5, 0x20}, .on = 1,
     .mode = {6, 0x38}, .modes = {4, 3, 1, 2, 7}, .temp = {7, 0x0F}, .half = {7, 0x10}, .t0 = 16, .tmin = 16, .tmax = 31,
     .fan = {9, 0x07}, .fans = {0, 5, 1, N, 2, 3, 4, N}, .v = {9, 0x78}, .von = 15, .voff = 8, .h = {8, 0xF0}, .hon = 8, .hoff = 3},
    {"Mitsubishi136", .len = 17, HEAD("\x23\xCB\x26\x21\0\0\0\x01\x04", 5), .sum = S_HALF, .power = {5, 0x40}, .on = 1, .mode = {6, 0x07}, .modes = {3, 1, 2, 5, 0},
     .temp = {6, 0xF0}, .t0 = 16, .tmin = 17, .tmax = 30, .fan = {7, 0x06}, .fans = {N, 0, 1, N, 2, N, 3, N}, .v = {7, 0xF0}, .von = 12, .voff = 2},
    {"Mitsubishi112", .fix = X_MITSUBISHI112, .len = 14, HEAD("\x23\xCB\x26\x01\0\x20", 5), ENDS(S_ADD, 0, 0, "\x0D"), .flags = F_DOWN, .power = {5, 0x04}, .on = 1, .mode = {6, 0x07}, .modes = {7, 3, 1, 2, N},
     .temp = {7, 0x0F}, .t0 = 31, .tmin = 16, .tmax = 31, .fan = {8, 0x07}, .fans = {N, 2, 3, N, 5, N, 0, N}, .v = {8, 0x38}, .von = 7, .voff = 3,
     .h = {12, 0x3C}, .hon = 12, .hoff = 3},
    {"MitsubishiHeavy152", .len = 19, HEAD("\xAD\x51\x3C\xE5\x1A\0\0\0\0\0\0\0\0\0\0\0\0\x80", 5), .sum = S_INV, .from = 3, .power = {5, 0x08}, .on = 1, .mode = {5, 0x07}, .modes = {0, 1, 4, 2, 3},
     .temp = {7, 0x0F}, .t0 = 17, .tmin = 17, .tmax = 31, .fan = {9, 0x0F}, .fans = {0, 6, 1, N, 2, 3, 4, 8}, .v = {11, 0xE0}, .voff = 6, .h = {13, 0x0F}, .hoff = 8},
    {"MitsubishiHeavy88", .len = 11, HEAD("\xAD\x51\x3C\xD9\x26", 5), .sum = S_INV, .from = 3, .flags = F_BETA, .fix = X_HEAVY88, .power = {9, 0x08}, .on = 1, .mode = {9, 0x07}, .modes = {0, 1, 4, 2, 3},
     .temp = {9, 0xF0}, .t0 = 17, .tmin = 17, .tmax = 31, .fan = {7, 0xE0}, .fans = {0, 7, 2, N, 3, N, 4, 6}, .v = {7, 0x18}, .von = 2, .h = {5, 0xCC}, .hon = 0x20},
    {"Fujitsu", "FujitsuAc", .len = 16, HEAD("\x14\x63\0\x10\x10\xFE\x09\x30\0\0\0\0\0\0\x20", 8), OFF("\x14\x63\0\x10\x10\x02\xFD"), ENDS(S_SUB, 7, 0, "\x0F"), FUJITSU_ROW,
     .temp = {8, 0xF0}, .t0 = 16, .h = {10, 0x20}, .hon = 1},
    {"FujitsuArrew4e", "FujitsuAc", .len = 16, HEAD("\x14\x63\0\x10\x10\xFE\x09\x31\0\0\0\0\0\0\x20", 8), OFF("\x14\x63\0\x10\x10\x02\xFD"), ENDS(S_SUB, 7, 0, "\x0F"), FUJITSU_ROW,
     .flags = F_HALF, .temp = {8, 0xFC}, .t0 = 8, .h = {10, 0x20}, .hon = 1},
    {"FujitsuArdb1", "FujitsuAc", .len = 15, HEAD("\x14\x63\0\x10\x10\xFC\x08\x30", 8), OFF("\x14\x63\0\x10\x10\x02"), ENDS(S_SUB, 0, 0x9B, "\x0E"), FUJITSU_ROW,
     .temp = {8, 0xF0}, .t0 = 16},
    {"Toshiba", .len = 9, HEAD("\xF2\x0D\x03\xFC\x01", 5), ENDS(S_XOR, 0, 0, "\x08"), .power = {6, 0x07}, .stop = 7, .mode = {6, 0x07}, .modes = {0, 1, 3, 2, 4},
     .temp = {5, 0xF0}, .t0 = 17, .tmin = 17, .tmax = 30, .fan = {6, 0xE0}, .fans = {0, N, 2, 3, 4, 5, 6, N}},
    {"Panasonic", "PanasonicAc", .len = 27, HEAD("\x02\x20\xE0\x04\0\0\0\x06\x02\x20\xE0\x04\0\0\0\x80\0\0\0\x0E\xE0\0\0\x81", 12), ENDS(S_ADD, 0, 0xF4, "\x1A"), .power = {13, 0x01}, .on = 1,
     .mode = {13, 0xF0}, .modes = {0, 3, 4, 2, 6}, .temp = {14, 0x3E}, .tmin = 16, .tmax = 30, .fan = {16, 0xF0}, .fans = {10, N, 3, 4, 5, 6, 7, N},
     .v = {16, 0x0F}, .von = 15, .voff = 3, .tfix = M(FAN), .tcode = 27},
    {"HitachiAc424", .len = 53, HEAD("\x01\x10\0\x40\0\xFF\0\xCC\0\0\0\x13\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\xE1\0\0\0\0\0\x80\0\x03\0\x01\0\x88\0\0\0\0\0\xFF\0\xFF\0\xFF\0\xFF", 4), HITACHI_ROW},
    {"HitachiAc344", "HitachiAc", .len = 43, HEAD("\x01\x10\0\x40\0\xFF\0\xCC\0\0\0\x13\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\xE1\0\0\0\0\0\x80\0\x03", 4), HITACHI_ROW,
     .v = {37, 0x20}, .von = 1, .h = {35, 0x07}, .hoff = 3},
    {"Hitachi", "HitachiAc", .len = 28, HEAD("\x01\x10\x30\x40\xBF\x01\xFE\x11\x12\x08\0\0\0\0\x06\x06\0\0\0\0\0\0\0\0\x01", 9), ENDS(S_SUB, 0, 62, "\x1B"), .flags = F_LOWEST, .fix = X_HITACHI, .power = {17, 0x80}, .on = 1,
     .mode = {10, 0xFF}, .modes = {2, 4, 3, 5, 12}, .temp = {11, 0xFE}, .tmin = 16, .tmax = 32, .fan = {13, 0xFF}, .fans = {1, N, 2, N, 3, N, 5, N},
     .v = {14, 0x01}, .von = 1, .h = {15, 0x01}, .hon = 1, .tfix = M(FAN), .tcode = 64, .ffix = M(DRY), .fcode = 2},
    {"Samsung", "SamsungAc21", .len = 21, HEAD("\x02\x02\0\0\0\0\xC0\x01\x02\0\0\0\0\0\x01\x02\0\x71\0\x01\xC0", 1), .sum = S_BITS, .flags = F_SWING4, .fix = X_SAMSUNG, .power = {20, 0x30}, .on = 3,
     .mode = {19, 0x70}, .modes = {0, 1, 4, 2, 3}, .temp = {18, 0xF0}, .t0 = 16, .tmin = 16, .tmax = 30, .fan = {19, 0x0E}, .fans = {0, N, 2, N, 4, N, 5, N},
     .v = {16, 0x70}, .von = 2, .voff = 7, .hon = 3, .hoff = 4, .ffix = M(AUTO), .fcode = 6},
    {"LG2", LG_ROW, .fans = {5, 0, 1, N, 2, N, 4, N}},
    {"LG2-AKB74955603", "LG2", LG_ROW, .fans = {5, 0, 9, N, 2, N, 10, 4}},
    {"LG", "LG28", LG_ROW, .fans = {5, 0, 1, N, 2, N, 4, N}},
    {"Haier", .len = 9, HEAD("\xA5\0\x20\0\x0C", 1), ENDS(S_ADD, 0, 0, "\x08"), .power = {1, 0x0F}, .on = 1, .mode = {6, 0xE0}, .modes = {0, 1, 3, 2, 4},
     .temp = {1, 0xF0}, .t0 = 16, .tmin = 16, .tmax = 30, .fan = {5, 0xC0}, .fans = {0, N, 3, N, 2, N, 1, N}},
    {"HaierYrw02", "Haier", .len = 14, HEAD("\xA6\0\0\x02", 0), ENDS(S_ADD, 0, 0, "\x0D"), .fix = X_HAIER, HAIER_ROW, .h = {2, 0xE0}, .hon = 7},
    {"Haier160", "Haier", .len = 20, HEAD("\xA6\0\0\0\0\0\0\0\0\0\0\0\0\0\xB5", 0), ENDS(S_ADD, 0, 0, "\x0D\x13"), .fix = X_HAIER160, HAIER_ROW},
    {"Haier176", "Haier", .len = 22, HEAD("\xA6\0\0\x02\0\0\0\0\0\0\0\0\0\0\xB7", 0), ENDS(S_ADD, 0, 0, "\x0D\x15"), .fix = X_HAIER176, HAIER_ROW, .h = {2, 0xE0}, .hon = 7},
    {"Tcl112", .fix = X_TCL, HEAD("\x23\xCB\x26\x01\0\x20\0\0\0\0\0\0\x80", 4), TCL_ROW},
    {"Teknopoint", HEAD("\x23\xCB\x26\x01\0\x20", 4), TCL_ROW},
    {"Ballu", .len = 13, HEAD("\xC3\0\0\0\0\0\0\0\0\0\0\x08", 1), ENDS(S_ADD, 0, 0, "\x0C"), .power = {9, 0x20}, .on = 1, .mode = {6, 0xE0}, .modes = {0, 1, 4, 2, 6},
     .temp = {1, 0xF8}, .t0 = 8, .tmin = 16, .tmax = 32, .fan = {4, 0xE0}, .fans = {5, N, 3, N, 2, N, 1, N}, .v = {1, 0x07}, .voff = 7, .h = {2, 0xE0}, .hoff = 7},
};
#define COUNT (int)(sizeof(MODELS) / sizeof(MODELS[0]))

static const model_t *model(int id) { return id > 0 && id <= COUNT ? &MODELS[id - 1] : NULL; }
static const char *proto(const model_t *m) { return m->proto ? m->proto : m->name; }

static int get(const uint8_t *b, fld_t f) { return f.mask ? (b[f.at] & f.mask) >> __builtin_ctz(f.mask) : 0; }
static void put(uint8_t *b, fld_t f, int v)
{
    if (f.mask) b[f.at] = (b[f.at] & ~f.mask) | (v << __builtin_ctz(f.mask) & f.mask);
}
static int find(const uint8_t *codes, int n, int code)
{
    for (int i = 0; i < n; i++)
        if (codes[i] == code) return i;
    return -1;
}
static uint8_t reverse(uint8_t x)
{
    uint8_t r = 0;
    for (int i = 0; i < 8; i++) r |= (x >> i & 1) << (7 - i);
    return r;
}

// Writes the checksums. A received frame is good when this changes nothing.
static void seal(const model_t *m, uint8_t *b)
{
    int i = m->from;
    switch (m->sum)
    {
    case S_ADD: case S_SUB: case S_XOR: case S_SUBREV:
        for (const char *e = m->ends; *e; e++)
        {
            uint8_t s = m->init;
            for (; i < *e; i++) s = m->sum == S_ADD ? s + b[i] : m->sum == S_XOR ? s ^ b[i] : s - (m->sum == S_SUB ? b[i] : reverse(b[i]));
            b[i++] = m->sum == S_SUBREV ? reverse(s) : s;
        }
        break;
    case S_INV:
        for (; i + 1 < m->len; i += 2) b[i + 1] = ~b[i];
        break;
    case S_HALF:
        for (i = 5; i < 11; i++) b[i + 6] = ~b[i];
        break;
    case S_NIBBLE:
        for (; i < m->len; i += 8, b += 8)
        {
            int s = 10;
            for (int k = 0; k < 7; k++) s += k < 4 ? b[k] & 15 : b[k] >> 4;
            b[7] = (b[7] & 15) | s << 4;
        }
        break;
    case S_BITS:
        for (; i < m->len; i += 7, b += 7)
        {
            b[1] &= 0x0F;
            b[2] &= 0xF0;
            int s = 0xFF;
            for (int k = 0; k < 7; k++) s -= __builtin_popcount(b[k]);
            b[1] |= s << 4;
            b[2] |= s >> 4;
        }
        break;
    case S_LG: b[3] = ((b[1] >> 4) + (b[1] & 15) + (b[2] >> 4) + (b[2] & 15)) << 4; break;
    default: break;
    }
}

static uint8_t coolix(int n) // 17..30 C = 0..13
{
    static const uint8_t T[] = {0, 1, 3, 2, 6, 7, 5, 4, 12, 13, 9, 8, 10, 11, 14};
    return T[n];
}

// Received frame -> bytes as in the table. false = this model never sends it
static bool fix_in(const model_t *m, const ir_proto_t *p, uint8_t *b)
{
    switch (m->fix)
    {
    case X_COOLIX:
        for (int t = 0; t < 15; t++)
            if (coolix(t) == b[2] >> 4)
            {
                b[2] = (b[2] & 15) | t << 4;
                return true;
            }
        return false;
    case X_MIDEA:
        if (b[2] & 0x20) // degrees F from 62: change to C
        {
            const int c = ((b[2] & 0x1F) * 10 + 300 + 9) / 18;
            b[2] = (b[2] & 0xC0) | (c > 30 ? 13 : c - 17);
        }
        return true;
    case X_GREE: return (b[3] & 0xF0) == 0x50;
    case X_KELVINATOR: return (b[3] & 0xF0) == 0x50 && (b[11] & 0xF0) == 0x70 && !memcmp(b, b + 8, 3);
    case X_LG: return !(b[1] & 0xF0) && b[2] >> 4; // others: swing, light
    case X_FUJITSU: return !(b[8] & 0x02); // degrees F
    case X_HAIER: case X_HAIER160: case X_HAIER176:
        return (b[0] == 0xA6 || b[0] == 0x59) && !(b[10] & 0x20) && (m->fix == X_HAIER || b[14] == (uint8_t)m->head[14]);
    case X_MITSUBISHI112: return !(b[12] & 0x80);
    case X_TCL: return b[12] & 0x80 || !strcmp(ir_proto_name(p->id), proto(m));
    default: return true;
    }
}

// Another name under which the decoder may report the frames of this model: nearly the same timing, or one block less
static const char *alias(const model_t *m)
{
    return m->fix == X_FUJITSU ? "HitachiAc" : m->fix == X_TCL ? "Mitsubishi112" : m->fix == X_SAMSUNG ? "SamsungAc" : "";
}

// After the fields were written: bits that depend on them. was = the frame before was "on"
static void fix_out(const model_t *m, const ir_ac_state_t *s, bool was, uint8_t *b)
{
    const bool on = s->mode != IR_AC_OFF;
    const int mode = on ? s->mode : s->last;
    switch (m->fix)
    {
    case X_COOLIX:
        if (s->fan == IR_FAN_AUTO && (mode == IR_AC_AUTO || mode == IR_AC_DRY)) b[1] &= 0x1F;
        b[2] = (b[2] & 15) | coolix(b[2] >> 4) << 4;
        break;
    case X_GREE:
        if (!on) b[2] &= ~0x40; // remote YAW1F: set while on
        else if (!was) b[2] |= 0x40;
        b[3] &= ~0x04; // + 1 F
        // fall through
    case X_KELVINATOR:
    {
        const int v = b[4] & 15;
        const bool h = m->fix == X_KELVINATOR && (b[4] & 0x10);
        b[0] = (b[0] & ~0x40) | (h || (v & 1 && v != 3 && v != 5) ? 0x40 : 0);
        if (m->fix == X_GREE) break;
        const int f = b[14] >> 4 & 7;
        b[0] = (b[0] & ~0x30) | (f > 3 ? 3 : f) << 4;
        memcpy(b + 8, b, 3);
        break;
    }
    case X_SAMSUNG: b[6] = (b[6] & ~0x30) | (b[20] & 0x30); break;
    case X_MITSUBISHI:
        b[8] = (b[8] & 0xF0) | (mode == IR_AC_COOL ? 6 : mode == IR_AC_DRY ? 2 : mode == IR_AC_FAN ? 7 : 0);
        b[9] = (b[9] & 0x7F) | (b[9] & 7 ? 0 : 0x80);
        b[15] &= ~0x20; // 10 C heating
        break;
    case X_HEAVY88:
        if (s->swing & IR_SWING_V) b[5] &= ~0x02; // third bit of the vertical position
        break;
    case X_HAIER160:
        b[4] = (b[4] & 0x7F) | (mode == IR_AC_HEAT ? 0x80 : 0); // auxiliary heater
        // fall through
    case X_HAIER176: b[16] = (b[16] & 0x1F) | (s->fan == IR_FAN_AUTO ? 0 : b[5] & 0xE0);
        // fall through
    case X_HAIER: b[12] = (b[12] & 0xE0) | 5; break; // the key: power
    case X_HITACHI: b[9] = (b[9] & ~0x01) | (s->t2 == 32 && mode != IR_AC_FAN); break;
    case X_HITACHI2:
    {
        const int f = b[25] >> 4;
        b[9] = f == 1 ? 0x98 : f == 6 ? 0xA9 : 0x92;
        b[29] = (b[29] & ~0x30) | (f == 6 ? 0x30 : 0);
        b[11] = 0x13; // the key: power / mode
        break;
    }
    case X_DAIKIN2: b[6] = (b[6] & 0x7F) | (on ? 0 : 0x80); break;
    default: break;
    }
}

// Frame of this model -> bytes as in the table. 0 = not this model, 1 = state, 2 = frame for "off" without a state
static int load(const model_t *m, const ir_proto_t *p, uint8_t *b)
{
    const char *name = ir_proto_name(p->id);
    memset(b, 0, IR_DATA_MAX);
    memcpy(b, p->data, p->len <= IR_DATA_MAX ? p->len : 0);
    int len = p->len;
    if (!name || p->repeat) return 0;
    if (m->fix == X_SAMSUNG && len == 14 && !strcmp(name, alias(m))) // without the block of the timers
    {
        memcpy(b + 14, b + 7, 7);
        memcpy(b + 7, "\x01\xD2\x0F\0\0\0", 7);
        len = 21;
    }
    else if (m->offlen == 6 && !strcmp(name, "Kaseikyo")) // "off" of FujitsuArdb1: the same signal
    {
        b[0] = p->address;
        b[1] = p->address >> 8;
        for (int i = 0; i < 4; i++) b[2 + i] = p->command >> 8 * i;
        len = 6;
    }
    else if (strcmp(name, proto(m)) && strcmp(name, alias(m))) return 0;
    if (m->fix == X_LG)
    {
        b[0] = p->address;
        b[1] = p->command >> 12;
        b[2] = p->command >> 4;
        b[3] = p->command << 4;
        len = p->address >> 8 || p->command >> 20 ? 0 : 4;
    }
    uint8_t x[IR_DATA_MAX];
    memcpy(x, b, sizeof(x));
    if (m->fix == X_FUJITSU) x[2] &= ~0x30; // number of the unit
    if (m->off && len == m->offlen && !memcmp(x, m->off, len)) return 2;
    if (len != m->len || memcmp(x, m->head, m->sig)) return 0;
    memcpy(x, b, sizeof(x));
    seal(m, x);
    return !memcmp(x, b, sizeof(x)) && fix_in(m, p, b);
}

static bool read_state(const model_t *m, const uint8_t *b, ir_ac_state_t *s)
{
    int mode = find(m->modes, 5, get(b, m->mode)) + 1;
    const int t = get(b, m->temp), f = get(b, m->fan);
    const bool off = !m->off && get(b, m->power) == m->stop;
    if (m->fix == X_COOLIX && t == m->tcode && mode == IR_AC_DRY) mode = IR_AC_FAN;
    if (!mode && !off) return false;
    s->mode = off ? IR_AC_OFF : mode;
    if (mode) s->last = mode;
    if (!(m->tfix >> mode & 1))
    {
        const int t2 = m->flags & F_HALF ? t + 2 * m->t0 : (m->flags & F_DOWN ? m->t0 - t : t + m->t0) * 2 + get(b, m->half);
        if (t2 >= m->tmin * 2 && t2 <= m->tmax * 2) s->t2 = t2;
        else if (m->flags & F_STRICT) return false;
    }
    if (!(m->ffix >> mode & 1))
    {
        int fan = find(m->fans, IR_AC_FANS, f);
        if (m->fix == X_COOLIX && !f) fan = IR_FAN_AUTO; // auto and dry
        if (fan >= 0) s->fan = fan;
        else if (m->flags & F_STRICT) return false;
    }
    const int v = get(b, m->v);
    if (m->flags & F_SWING4) s->swing = v == m->von ? IR_SWING_V : v == m->hon ? IR_SWING_H : v == m->hoff ? IR_SWING_BOTH : IR_SWING_OFF;
    else if (m->v.mask)
        s->swing = (v == m->von && !(m->fix == X_HEAVY88 && b[5] & 0x02) ? IR_SWING_V : 0) | (m->h.mask && get(b, m->h) == m->hon ? IR_SWING_H : 0);
    return true;
}

// keep: a flap that does not swing stays in the position of the scanned frame
static void swing(uint8_t *b, fld_t f, bool on, int von, int voff, bool keep)
{
    if (on || !keep || get(b, f) == von) put(b, f, on ? von : voff);
}

int ir_ac_find(const char *name, int len)
{
    for (int i = 0; i < COUNT; i++)
        if ((int)strlen(MODELS[i].name) == len && !memcmp(MODELS[i].name, name, len)) return i + 1;
    return 0;
}

const char *ir_ac_name(int id) { return model(id) ? model(id)->name : NULL; }
bool ir_ac_beta(int id) { return model(id) && model(id)->flags & F_BETA; }
int ir_ac_proto(int id) { return model(id) ? ir_proto_find(proto(model(id)), strlen(proto(model(id)))) : 0; }

void ir_ac_caps(int id, ir_ac_caps_t *out)
{
    const model_t *m = model(id);
    *out = (ir_ac_caps_t){0};
    if (!m) return;
    out->modes = 1 << IR_AC_OFF;
    for (int i = 0; i < 5; i++) out->modes |= (m->modes[i] != NO) << (i + 1);
    for (int i = 0; i < IR_AC_FANS; i++) out->fans |= (m->fans[i] != NO) << i;
    if (m->v.mask) out->swings = m->h.mask || m->flags & F_SWING4 ? 0x0F : 1 << IR_SWING_OFF | 1 << IR_SWING_V;
    out->tmin = m->tmin;
    out->tmax = m->tmax;
    out->half = m->flags & F_HALF || m->half.mask;
}

const char *ir_ac_pack(int id, const ir_ac_state_t *s, const ir_proto_t *base, ir_proto_t *out)
{
    const model_t *m = model(id);
    if (!m) return "noModel";
    uint8_t b[IR_DATA_MAX];
    if (base && !ir_ac_unpack(id, base, &(ir_ac_state_t){0})) return "badCode";
    const int have = base ? load(m, base, b) : 0;
    ir_ac_caps_t c;
    ir_ac_caps(id, &c);
    const bool on = s->mode != IR_AC_OFF;
    const int mode = on ? s->mode : s->last;
    if (!mode || mode >= IR_AC_MODES || !(c.modes >> mode & 1) || s->fan >= IR_AC_FANS || !(c.fans >> s->fan & 1) ||
        s->swing >= IR_AC_SWINGS || !((c.swings | 1) >> s->swing & 1) || s->t2 < c.tmin * 2 || s->t2 > c.tmax * 2 || (s->t2 & 1 && !c.half)) return "badValue";

    const uint8_t unit = m->fix == X_FUJITSU && have ? b[2] : 0;
    int len = m->len;
    if (have != 1)
    {
        memset(b, 0, sizeof(b));
        memcpy(b, m->head, m->headlen);
    }
    if (!on && m->off)
    {
        memset(b, 0, sizeof(b));
        memcpy(b, m->off, len = m->offlen);
    }
    else
    {
        const bool was = get(b, m->power) == m->on;
        if (on) put(b, m->power, m->on);
        put(b, m->mode, m->modes[mode - 1]);
        put(b, m->temp, m->tfix >> mode & 1 ? m->tcode : m->flags & F_HALF ? s->t2 - 2 * m->t0 : m->flags & F_DOWN ? m->t0 - s->t2 / 2 : s->t2 / 2 - m->t0);
        put(b, m->half, s->t2 & 1);
        int f = m->fans[s->fan];
        if (mode == IR_AC_FAN && m->flags & F_LOWEST && s->fan == IR_FAN_AUTO) f = m->fans[m->fans[IR_FAN_QUIET] == NO ? IR_FAN_LOW : IR_FAN_QUIET];
        put(b, m->fan, m->ffix >> mode & 1 ? m->fcode : f);
        if (m->flags & F_SWING4)
        {
            const uint8_t code[] = {m->voff, m->von, m->hon, m->hoff};
            put(b, m->v, code[s->swing]);
        }
        else
        {
            swing(b, m->v, s->swing & IR_SWING_V, m->von, m->voff, have == 1);
            swing(b, m->h, s->swing & IR_SWING_H, m->hon, m->hoff, have == 1);
        }
        if (!on) put(b, m->power, m->stop);
        fix_out(m, s, was, b);
    }
    if (m->fix == X_FUJITSU) b[2] = unit;
    if (len == m->len) seal(m, b);
    *out = (ir_proto_t){.id = ir_ac_proto(id), .len = m->fix == X_LG ? 0 : len};
    if (m->fix == X_LG)
    {
        out->address = b[0];
        out->command = b[1] << 12 | b[2] << 4 | b[3] >> 4;
    }
    else memcpy(out->data, b, len);
    return NULL;
}

bool ir_ac_unpack(int id, const ir_proto_t *p, ir_ac_state_t *s)
{
    const model_t *m = model(id);
    uint8_t b[IR_DATA_MAX];
    const int have = m ? load(m, p, b) : 0;
    ir_ac_state_t x = *s;
    if (!have) return false;
    if (have == 2) x.mode = IR_AC_OFF;
    else if (!read_state(m, b, &x)) return false;
    *s = x;
    return true;
}
