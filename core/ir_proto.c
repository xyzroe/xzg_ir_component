// Table-driven protocol codec. Every protocol is a timing row plus a small program that lists what is on the air in order.
// One interpreter runs the program in both directions: encoding emits the pulses, decoding checks and reads them, so a
// decoded code always gives the same frame when it is sent again.
// Parameters and names: home-assistant-libs/infrared-protocols (MIT); further ones from the documentation of
// IRremoteESP8266 and IRMP (timing values only, no code).
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "ir_proto.h"

// ---- programs ----
enum { // operand bytes follow
    O_END,
    O_HDR,  // header mark + space
    O_STOP, // stop mark (m0)
    O_GAP,  // stop mark and a space of 2 us units (2 bytes)
    O_MARK, O_SPACE, // us (2 bytes)
    O_COPY, // end of the first of n frames, gap as O_GAP; must be the last operation
    O_DATA, // n data bits, 0 = whole bytes up to the end of the block
    O_UART, // data bytes up to the end of the frame, each between a 1 and a 0 bit
    O_SAME, O_INV, // the last n data bits once more / inverted
    O_CONST, // n bits with the value v
    O_TOGGLE, // n equal bits, any value when received, 0 when sent
    O_ADDR, O_CMD, O_NADDR, O_NCMD, // n bits from bit s of the address / command, N = inverted
    O_NEXT, // 8 bits: command + n
    O_OPT,  // the rest may be missing when received (cut off by the idle time)
    O_XADDR, O_YADDR, // second address byte: inverted (X) or equal (Y) to the first, else bits 8-15 of the address
};
#define US(us) (us) / 2 >> 8, (us) / 2 & 255
#define H O_HDR
#define E O_STOP
#define G(us) O_GAP, US(us)
#define M(us) O_MARK, (us) >> 8, (us) & 255
#define P(us) O_SPACE, (us) >> 8, (us) & 255
#define Z(n, us) O_COPY, n, US(us)
#define B(n) O_DATA, n
#define D(n) O_DATA, (n) * 8
#define R(n) O_SAME, (n) * 8
#define I(n) O_INV, (n) * 8
#define K(n, v) O_CONST, n, v
#define T(n) O_TOGGLE, n
#define A(n, s) O_ADDR, n, s
#define C(n, s) O_CMD, n, s
#define NA(n, s) O_NADDR, n, s
#define NC(n, s) O_NCMD, n, s

enum { // how a bit looks like
    PULSE,     // mark m0 / m1, space s0 / s1
    MULTI2, MULTI4, // 2 / 4 bits: mark m0, space s0 + value * s1
    LEVELS,    // from here on levels of m0 us each; a mark is s0 us longer, a space s1 us shorter
    BI10 = LEVELS, BI01, // biphase, 1 = mark + space / space + mark
    NRZ, NRZ_INV, // 1 = mark / space
    KIND = 7,
    MSB = 8,   // first bit = highest
    PERIOD = 16, // gap counts from the start of the frame
    NECREP = 32, // a held key sends 9 ms, 2.25 ms, stop
    SHORT = 64,  // a held key repeats without the header
};
typedef struct {
    const char *name;
    const uint8_t *prog;
    uint16_t hm, hs, m0, s0, m1, s1; // us
    uint32_t gap : 12;               // after the frame, 100 us, 0 = pause of the sender
    uint32_t mod : 12;               // 100 Hz
    uint32_t flags : 8;
} def_t;
#define PROG(...) (const uint8_t[]){__VA_ARGS__, O_END}
#define PD(m, zero, one) m, zero, m, one
#define PW(s, zero, one) zero, s, one, s
#define ANY PROG(H, D(0), E) // header, bytes, stop

#pragma GCC diagnostic ignored "-Wmissing-field-initializers" // no flags = 0
static const def_t DEFS[] = {
    // Remote controls: address + command. Of two that fit equally well the first is taken.
    {"NEC", PROG(H, A(8, 0), O_XADDR, C(8, 0), NC(8, 0), E), 9000, 4500, PD(562, 562, 1687), 1080, 380, PERIOD | NECREP},
    {"Samsung32", PROG(H, A(8, 0), O_YADDR, C(8, 0), NC(8, 0), E), 4500, 4500, PD(560, 560, 1690), 1080, 380, PERIOD},
    {"LG28", PROG(H, A(8, 0), C(20, 0), E), 8000, 4000, PD(600, 550, 1600), 1080, 380, MSB | PERIOD | NECREP},
    {"LG2", PROG(H, A(8, 0), C(20, 0), E), 3200, 9900, PD(550, 550, 1600), 1080, 380, MSB | PERIOD | NECREP},
    {"Sony", PROG(H, C(7, 0), A(5, 0)), 2400, 600, PW(600, 600, 1200), 450, 400, PERIOD},
    {"Sony15", PROG(H, C(7, 0), A(8, 0)), 2400, 600, PW(600, 600, 1200), 450, 400, PERIOD},
    {"Sony20", PROG(H, C(7, 0), A(13, 0)), 2400, 600, PW(600, 600, 1200), 450, 400, PERIOD},
    {"RC5", PROG(K(1, 1), NC(1, 6), T(1), A(5, 0), C(6, 0)), 0, 0, 889, 0, 0, 0, 1140, 360, BI01 | MSB | PERIOD},
    {"RC6", PROG(H, K(1, 1), C(3, 8), T(2), A(8, 0), C(8, 0)), 2664, 888, 444, 0, 0, 0, 1070, 360, BI10 | MSB | PERIOD},
    {"RC6A", PROG(H, K(4, 14), T(2), A(16, 0), T(1), C(15, 0)), 2664, 888, 444, 0, 0, 0, 1070, 360, BI10 | MSB | PERIOD},
    {"RC6A31", PROG(H, K(4, 14), T(2), A(15, 0), C(16, 0)), 2664, 888, 444, 0, 0, 0, 1070, 360, BI10 | MSB | PERIOD},
    {"JVC", PROG(H, A(8, 0), C(8, 0), E), 8400, 4200, PD(525, 525, 1725), 600, 380, PERIOD | SHORT},
    {"Panasonic", PROG(H, K(8, 2), K(8, 32), A(16, 0), C(16, 0), E), 3368, 1684, PD(421, 421, 1263), 1300, 380, PERIOD},
    {"Kaseikyo", PROG(H, A(16, 0), C(32, 0), E), 3368, 1684, PD(421, 421, 1263), 1300, 380, PERIOD},
    {"Denon", PROG(A(5, 0), C(8, 0), K(2, 0), G(40000), O_OPT, A(5, 0), NC(8, 0), K(2, 3), E), 0, 0, PD(320, 680, 1680), 400, 380},
    {"Sharp", PROG(A(5, 0), C(8, 0), K(2, 1), G(40000), O_OPT, A(5, 0), NC(8, 0), K(2, 2), E), 0, 0, PD(320, 680, 1680), 400, 380},
    {"Pioneer", PROG(H, A(8, 0), O_XADDR, C(8, 0), NC(8, 0), E), 9000, 4500, PD(562, 562, 1687), 900, 400, PERIOD | NECREP},
    {"NEC32", PROG(H, A(16, 0), C(16, 0), E), 9000, 4500, PD(562, 562, 1687), 1080, 380, PERIOD | NECREP},
    {"Samsung", PROG(H, A(16, 0), C(16, 0), E), 4500, 4500, PD(560, 560, 1690), 1080, 380, PERIOD},
    {"Samsung36", PROG(H, A(16, 0), G(4500), C(20, 0), E), 4500, 4500, PD(500, 500, 1500), 590, 380, MSB},
    {"SamsungAH", PROG(H, A(16, 0), C(32, 0), E), 2500, 1900, PD(450, 450, 1100), 400, 380},
    {"LG32", PROG(H, A(16, 0), C(16, 0), E), 8000, 4000, PD(600, 550, 1600), 1080, 380, MSB | PERIOD | NECREP},
    {"Marantz", PROG(K(1, 1), NC(1, 6), T(1), A(5, 0), P(3556), C(6, 0), C(6, 8)), 0, 0, 889, 0, 0, 0, 1140, 360, BI01 | MSB | PERIOD},
    {"RCA", PROG(H, A(4, 0), C(8, 0), NA(4, 0), NC(8, 0), E), 4000, 4000, PD(500, 1000, 2000), 640, 560, MSB | PERIOD},
    {"Nikai", PROG(H, C(24, 0), E), 4000, 4000, PD(500, 1000, 2000), 640, 380, MSB | PERIOD},
    {"Sanyo", PROG(H, A(13, 0), NA(13, 0), C(8, 0), NC(8, 0), E), 9000, 4500, PD(562, 562, 1687), 1080, 380, PERIOD | NECREP},
    {"Aiwa", PROG(H, A(26, 0), C(16, 0), E), 9000, 4500, PD(562, 562, 1687), 1080, 380, MSB | PERIOD | NECREP},
    {"NEC16", PROG(H, A(8, 0), C(8, 0), E), 9000, 4500, PD(562, 562, 1687), 1080, 380, PERIOD | NECREP},
    {"Mitsubishi16", PROG(A(8, 0), C(8, 0), E), 0, 0, PD(300, 900, 2100), 281, 330, MSB},
    {"Mitsubishi2", PROG(H, A(8, 0), G(4200), C(8, 0), E), 8400, 4200, PD(560, 520, 1560), 285, 330, MSB},
    {"GEAC", PROG(H, A(8, 0), G(4500), C(8, 0), E), 9000, 4500, PD(562, 562, 1687), 0, 380, MSB},
    {"Proton", PROG(H, A(8, 0), G(4000), C(8, 0), E), 8000, 4000, PD(500, 500, 1500), 0, 385},
    {"Dish", PROG(H, C(16, 0), Z(4, 6100)), 400, 6100, PD(400, 2800, 1700), 61, 576, MSB | SHORT},
    {"Dyson", PROG(H, C(13, 0), A(2, 0), E), 2280, 720, PD(780, 720, 1500), 0, 360, MSB},
    {"DysonCool", PROG(H, C(13, 0), A(2, 0), E), 2440, 870, PD(850, 850, 1660), 0, 380, MSB},
    {"CanalSat", PROG(K(1, 1), A(13, 0), T(1), K(1, 0), C(7, 0), K(1, 0)), 0, 0, 250, 0, 0, 0, 0, 555, BI10 | MSB},
    {"CanalSatLD", PROG(K(1, 1), A(13, 0), T(1), K(1, 0), C(7, 0), K(1, 0)), 0, 0, 320, 0, 0, 0, 0, 560, BI10 | MSB},
    {"Gobox", PROG(K(8, 0x64), K(7, 0x62), C(17, 0), E), 0, 0, PD(580, 545, 1640), 20, 380, MSB},
    {"Hob2Hood", PROG(K(1, 0), C(8, 0), O_NEXT, 1, O_NEXT, 2), 0, 0, 700, 300, 0, 200, 0, 380, NRZ_INV | MSB},
    {"Roomba", PROG(C(8, 0)), 0, 0, 1000, 3000, 3000, 1000, 180, 380, MSB},
    {"MagiQuest", PROG(D(7)), 0, 0, 288, 864, 576, 576, 0, 380, MSB},
    {"MagiQuestLegacy", PROG(K(2, 0), A(32, 0), C(16, 0), E), 0, 0, 288, 864, 576, 576, 0, 380, MSB},
    {"Symphony", PROG(C(12, 0)), 0, 0, 420, 1265, 1265, 420, 270, 380, MSB | PERIOD},
    {"Whynter", PROG(M(750), P(750), H, C(32, 0), E), 2850, 2850, PD(750, 750, 2150), 1080, 380, MSB | PERIOD},
    {"RCMM12", PROG(H, C(12, 0), E), 416, 277, 166, 277, 0, 167, 270, 360, MULTI2 | MSB | PERIOD},
    {"RCMM24", PROG(H, C(24, 0), E), 416, 277, 166, 277, 0, 167, 270, 360, MULTI2 | MSB | PERIOD},
    {"RCMM32", PROG(H, A(16, 0), C(16, 0), E), 416, 277, 166, 277, 0, 167, 270, 360, MULTI2 | MSB | PERIOD},
    {"XMP", PROG(D(4), G(13000), D(4), E), 0, 0, 210, 760, 0, 135, 800, 380, MULTI4 | MSB},
    {"Milestag2", PROG(H, C(14, 0)), 2400, 600, PW(600, 600, 1200), 320, 380, MSB},
    {"GICable", PROG(H, C(16, 0), E), 9000, 4400, PD(550, 2200, 4400), 1080, 390, MSB | PERIOD | NECREP},
    {"Lutron", PROG(K(1, 1), B(35)), 0, 0, 2288, 0, 0, 0, 1500, 400, NRZ | MSB},
    {"LegoPF", PROG(H, C(16, 0), E), 158, 1026, PD(158, 263, 553), 700, 380, MSB},
    {"Inax", PROG(H, C(24, 0), E), 9000, 4500, PD(560, 560, 1675), 400, 380, MSB},
    {"Zepeal", PROG(H, C(16, 0), E), 2330, 3380, 420, 1300, 1300, 420, 68, 380, MSB},
    {"Metz", PROG(H, T(1), A(3, 0), NA(3, 0), C(6, 0), NC(6, 0), E), 880, 2336, PD(473, 940, 1640), 0, 380, MSB},
    {"EliteScreens", PROG(C(32, 0)), 0, 0, 470, 1214, 1214, 470, 297, 380, MSB},
    {"Bose", PROG(H, C(16, 0), E), 1100, 1350, PD(555, 500, 1435), 400, 380},
    {"Arris", PROG(H, M(640), C(32, 0)), 2560, 1920, 320, 0, 0, 0, 775, 380, BI10 | MSB},
    {"Gorenje", PROG(C(8, 0), E), 0, 0, PD(1300, 1700, 5700), 0, 380, MSB},
    {"WowWee", PROG(H, C(11, 0), E), 6684, 723, PD(912, 723, 3259), 0, 380, MSB},
    {"Toto", PROG(H, B(39), Z(3, 36000)), 6000, 3000, PD(600, 520, 1667), 0, 380, MSB},
    // Parameters from IRMP
    {"Nokia", PROG(H, K(1, 1), C(8, 0), A(8, 0)), 500, 2500, 500, 0, 0, 0, 1000, 380, BI10},
    {"Thomson", PROG(A(4, 0), T(1), C(7, 0), E), 0, 0, PD(550, 2000, 4500), 350, 330, MSB},
    {"RECS80", PROG(K(1, 1), T(1), A(3, 0), C(6, 0), E), 0, 0, PD(158, 4902, 7432), 450, 380, MSB},
    {"RECS80Ext", PROG(H, T(1), A(4, 0), C(6, 0), E), 158, 3637, PD(158, 4902, 7432), 450, 380, MSB},
    {"FDC", PROG(H, A(8, 0), K(8, 0), K(8, 0), C(8, 0), NC(8, 0), E), 2085, 966, PD(300, 220, 715), 600, 380},
    {"RCCar", PROG(H, C(13, 0), E), 2000, 2000, PD(600, 900, 450), 400, 380},
    {"Nikon", PROG(H, C(2, 0), E), 2200, 27100, PD(500, 1500, 3500), 600, 380, MSB},
    {"Kathrein", PROG(H, A(4, 0), T(1), C(7, 0), E), 210, 6218, PD(210, 1400, 3000), 350, 380, MSB},
    {"Telefunken", PROG(H, C(15, 0), E), 600, 1500, PD(600, 600, 1500), 220, 380, MSB},
    {"Vincent", PROG(H, A(16, 0), C(16, 0), E), 2500, 4600, PD(550, 550, 1540), 400, 380, MSB},
    {"Technics", PROG(H, C(11, 0), NC(11, 0), E), 3368, 1684, PD(421, 421, 1263), 400, 380},
    {"Pentax", PROG(H, C(6, 0), E), 13000, 3000, PD(1000, 1000, 3000), 600, 380, MSB},
    {"IRMP16", PROG(H, C(16, 0), E), 842, 1052, PD(421, 421, 842), 400, 380},
    // Air conditioners: bytes as sent, the checksum is not calculated. Fixed layouts first.
    {"PanasonicAc", PROG(H, D(8), G(10000), H, D(0), E), 3368, 1684, PD(421, 421, 1263), 0, 380},
    {"PanasonicAc32", PROG(H, D(4), H, R(4), H, G(13946), H, D(4), H, R(4), H, E), 3543, 3450, PD(920, 828, 2575), 139, 367},
    {"DaikinAc", PROG(K(5, 0), G(32300), H, D(8), G(32300), H, D(8), G(32300), H, D(19), E), 3400, 1700, PD(425, 425, 1275), 323, 380},
    {"DaikinArc", PROG(M(9950), P(25100), H, D(20), G(35000), H, D(19), E), 3450, 1760, PD(400, 480, 1300), 350, 380},
    {"DaikinArcQuery", PROG(M(9950), P(25100), H, D(8), E), 3450, 1760, PD(400, 480, 1300), 350, 380},
    {"DaikinBrc", PROG(H, D(7), G(29410), H, D(15), E), 5070, 2140, PD(370, 710, 1780), 294, 380},
    {"Daikin64", PROG(M(9800), P(9800), M(9800), P(9800), H, D(8), G(20300), M(4600)), 4600, 2500, PD(350, 382, 954), 1000, 380},
    {"Daikin128", PROG(M(9800), P(9800), M(9800), P(9800), H, D(8), G(20300), D(8), M(4600)), 4600, 2500, PD(350, 382, 954), 203, 380},
    {"Daikin152", PROG(K(5, 0), G(25182), H, D(19), E), 3492, 1718, PD(433, 433, 1529), 252, 380},
    {"Daikin160", PROG(H, D(7), G(29650), H, D(13), E), 5000, 2145, PD(342, 700, 1786), 296, 380},
    {"Daikin200", PROG(H, D(7), G(29400), H, D(18), E), 4920, 2230, PD(290, 780, 1850), 294, 380},
    {"Daikin216", PROG(H, D(8), G(29650), H, D(19), E), 3440, 1750, PD(420, 450, 1300), 296, 380},
    {"Daikin312", PROG(K(5, 0), G(25100), H, D(20), G(35512), H, D(19), E), 3518, 1688, PD(453, 414, 1275), 355, 367},
    {"Mitsubishi", PROG(H, D(18), Z(2, 17500)), 3500, 1700, PD(430, 390, 1250), 0, 380},
    {"Mitsubishi112", PROG(H, D(14), E), 3450, 1696, PD(450, 385, 1250), 0, 380},
    {"Mitsubishi136", PROG(H, D(17), E), 3324, 1474, PD(467, 351, 1137), 0, 380},
    {"MitsubishiHeavy88", PROG(H, D(11), E), 3140, 1630, PD(370, 1220, 420), 0, 380},
    {"MitsubishiHeavy152", PROG(H, D(19), E), 3140, 1630, PD(370, 1220, 420), 0, 380},
    {"HitachiAc424", PROG(H, D(31), D(22), E), 3416, 1604, PD(463, 372, 1208), 1000, 380},
    {"HitachiAc1", PROG(H, D(13), E), 3400, 3400, PD(400, 500, 1250), 1000, 380, MSB},
    {"HitachiAc", ANY, 3300, 1700, PD(400, 500, 1250), 1000, 380},
    {"FujitsuAc", ANY, 3300, 1600, PD(420, 420, 1200), 80, 380},
    {"SharpAc", PROG(H, D(13), E), 3800, 1900, PD(470, 500, 1400), 0, 380},
    {"Teknopoint", PROG(H, D(14), E), 3600, 1600, PD(477, 530, 1200), 0, 380},
    {"SanyoAc152", PROG(H, D(19), E), 3300, 1725, PD(440, 405, 1290), 0, 380},
    {"SanyoAc88", PROG(H, D(11), Z(3, 3675)), 5400, 2000, PD(500, 750, 1500), 0, 380},
    {"SanyoAc", PROG(H, D(9), E), 8500, 4200, PD(500, 550, 1600), 0, 380},
    {"Coolix", PROG(H, D(1), I(1), D(1), I(1), D(1), I(1), Z(2, 5600)), 4480, 4480, PD(560, 560, 1680), 0, 380, MSB},
    {"Midea", PROG(H, D(6), G(5600), H, I(6), E), 4480, 4480, PD(560, 560, 1680), 0, 380, MSB},
    {"Samsung48", PROG(H, A(16, 0), C(8, 0), NC(8, 0), C(8, 8), NC(8, 8), E), 4500, 4500, PD(560, 560, 1690), 470, 380},
    {"Midea24", PROG(H, D(1), I(1), D(1), I(1), D(1), I(1), E), 9000, 4500, PD(560, 560, 1680), 1080, 380, PERIOD | NECREP},
    {"ToshibaRac", PROG(H, D(6), G(5480), H, R(6), G(5480), H, D(6), E), 4380, 4370, PD(540, 540, 1620), 54, 380, MSB},
    {"BoschAc", PROG(H, D(6), G(5235), H, D(6), G(5235), H, D(6), E), 4366, 4415, PD(456, 610, 1645), 0, 380, MSB},
    {"Toshiba", PROG(H, D(0), Z(2, 5480)), 4380, 4370, PD(540, 540, 1620), 54, 380, MSB},
    {"Gree", PROG(H, D(4), K(3, 2), G(19980), D(4), E), 9000, 4500, PD(620, 540, 1600), 200, 380},
    {"GreeYap1f", PROG(H, D(4), K(3, 2), G(19980), D(4), G(40000), H, D(4), K(3, 2), G(19980), D(4), E), 9000, 4500, PD(620, 540, 1600), 400, 380},
    {"Noblex", PROG(H, B(35), G(20000), B(32), E), 9000, 4500, PD(660, 520, 1640), 0, 380, MSB},
    {"Teco", PROG(H, B(35), E), 9000, 4440, PD(620, 580, 1650), 0, 380},
    {"Whirlpool", PROG(H, D(6), G(7960), D(8), G(7960), D(7), E), 9000, 4494, PD(572, 553, 1659), 0, 380},
    {"SamsungAc", PROG(M(690), P(17844), H, D(7), G(2886), H, D(7), E), 3086, 8864, PD(586, 436, 1432), 300, 380},
    {"SamsungAc21", PROG(M(690), P(17844), H, D(7), G(2886), H, D(7), G(2886), H, D(7), E), 3086, 8864, PD(586, 436, 1432), 300, 380},
    {"Ballu", PROG(H, D(13), E), 9000, 4500, PD(575, 550, 1675), 0, 380},
    {"Delonghi", PROG(H, D(8), E), 9000, 4500, PD(465, 670, 1750), 0, 380},
    {"DelonghiAc", PROG(H, D(8), E), 8984, 4200, PD(572, 510, 1558), 0, 380},
    {"Technibel", PROG(H, D(7), E), 8836, 4380, PD(523, 564, 1696), 0, 380, MSB},
    {"Kelon", PROG(H, D(6), E), 9000, 4600, PD(560, 600, 1680), 0, 380},
    {"Mirage", PROG(H, D(15), E), 8360, 4248, PD(554, 545, 1592), 0, 380},
    {"CarrierAc", PROG(H, D(4), G(20000), H, I(4), G(20000), H, R(4), E), 8532, 4228, PD(628, 532, 1320), 200, 380, MSB},
    {"CarrierAc40", PROG(H, D(5), Z(3, 130000)), 8402, 4166, PD(547, 497, 1540), 0, 380, MSB},
    {"CarrierAc84", PROG(H, B(76), M(1175)), 5850, 1175, 430, 1175, 1175, 430, 1000, 380},
    {"CarrierAc128", PROG(H, D(8), G(20600), M(4600), P(6700), M(9300), P(5000), D(8), G(20600), M(4600)), 4600, 2600, PD(340, 400, 1000), 1000, 380},
    {"Haier", PROG(M(3100), P(3100), H, D(0), E), 3100, 4400, PD(540, 580, 1650), 0, 380, MSB},
    {"Tcl112", PROG(H, D(14), E), 3100, 1650, PD(500, 350, 1100), 0, 380},
    {"PdPioneer28", PROG(H, D(14), G(10010), H, D(14), E), 3120, 1560, PD(520, 312, 1066), 100, 380, MSB},
    {"PdPioneer", PROG(H, D(14), E), 3120, 1560, PD(520, 312, 1066), 100, 380, MSB},
    {"Islandaire", PROG(H, D(14), E), 3608, 1520, PD(560, 408, 1208), 0, 380},
    {"Airton", PROG(H, D(7), E), 6630, 3350, PD(400, 430, 1260), 1000, 380},
    {"Argo", PROG(H, D(12)), 6400, 3300, PD(400, 900, 2200), 0, 380},
    {"Voltas", PROG(D(10), E), 0, 0, PD(1026, 554, 2553), 1000, 380, MSB},
    {"Trotec", PROG(H, D(9), G(6184), E), 5952, 7364, PD(592, 592, 1560), 15, 360},
    {"Trotec3550", PROG(H, D(9), E), 12000, 5130, PD(550, 500, 1950), 0, 380, MSB},
    {"Zhlt01", PROG(H, D(12), E), 6100, 7400, PD(500, 600, 1800), 0, 380},
    {"Neoclima", PROG(H, D(12), G(7391), E), 6112, 7391, PD(537, 571, 1651), 0, 380},
    {"Goodweather", PROG(H, D(1), I(1), D(1), I(1), D(1), I(1), D(1), I(1), D(1), I(1), D(1), I(1), G(6820), E), 6820, 6820, PD(580, 1860, 580), 0, 380},
    {"Transcold", PROG(H, D(1), I(1), D(1), I(1), D(1), I(1), G(7563), E), 5944, 7563, PD(555, 1526, 3556), 0, 380, MSB},
    {"Remko", PROG(H, B(52), G(3492), O_OPT, E), 511, 3492, PD(511, 548, 1540), 0, 380, MSB},
    {"Amcor", PROG(H, D(8), M(1900), P(34300), H, R(8), M(1900)), 8200, 4200, 600, 1500, 1500, 600, 343, 380},
    {"Airwell", PROG(H, B(34), H, O_SAME, 34, H, O_SAME, 34, M(3800)), 2850, 2850, 950, 0, 0, 0, 1000, 380, BI01 | MSB},
    {"Corona", PROG(H, D(7), G(10800), H, D(7), G(10800), H, D(7), E), 3500, 1680, PD(450, 420, 1270), 108, 380},
    {"Vestel", PROG(H, D(7), E), 3110, 9066, PD(520, 480, 1535), 0, 380},
    {"Ecoclim", PROG(H, D(7), H, R(7), H, R(7), M(7820)), 5730, 1935, PD(440, 637, 1739), 0, 380, MSB},
    {"Truma", PROG(M(20200), P(1000), H, D(7), M(600)), 1800, 630, 1200, 630, 600, 630, 0, 380},
    {"Rhoss", PROG(H, D(12), K(1, 0), E), 3042, 4248, PD(648, 457, 1545), 0, 380},
    {"York", PROG(H, D(17), E), 4887, 2267, PD(612, 579, 1778), 0, 380},
    {"BluestarHeavy", PROG(H, D(13), M(4912)), 4912, 5058, PD(465, 1548, 572), 0, 380, MSB},
    {"Eurom", PROG(H, D(12), E), 3257, 3187, PD(454, 355, 1162), 500, 380, MSB},
    {"Ira211", PROG(H, M(800), P(7600), O_UART), 7600, 800, 800, 0, 0, 0, 76, 380, NRZ | MSB},
    {"Aeha", ANY, 3400, 1700, PD(425, 425, 1275), 80, 380}, // any other length
};
#define COUNT (int)(sizeof(DEFS) / sizeof(DEFS[0]))
#define DATA_MIN 5   // bytes, shortest block of unknown length
#define IDLE_US 3000 // shortest pause between frames

// ---- interpreter ----
typedef struct {
    const def_t *d;
    ir_proto_t *v;       // encoding: read, decoding: filled
    const int32_t *t;    // received timings, NULL = encoding
    int32_t *out;        // encoding: NULL = only count
    int n, i;            // encoding: count; decoding: length and position
    int32_t last, dur;   // encoding: last pulse, length of the frame
    int rem;             // LEVELS: rest of the current pulse, levels
    int bit;             // position in data[]
    uint32_t have[2];    // known bits of address, command
    bool again;          // copy of a known frame: compare
    int bonus;           // 1/1000: what speaks for this protocol
    uint32_t err, sum;   // decoding: difference and nominal length
} io_t;

static bool near(int32_t a, int32_t b) { return abs(a - b) <= b / 4 + 150; }

// One pulse, us > 0 = mark
static bool pulse(io_t *s, int32_t us)
{
    const def_t *d = s->d;
    const int kind = d->flags & KIND;
    if (!s->t)
    {
        s->dur += abs(us);
        if (s->n && (s->last > 0) == (us > 0)) s->last += us; // same level: one long pulse
        else if (!s->n && us < 0) { s->dur = 0; return true; } // starts with a mark
        else
        {
            if (kind >= LEVELS) us += us > 0 ? d->s0 : d->s1;
            s->last = us;
            if (++s->n > IR_TIMINGS_MAX) return false;
        }
        if (s->out) s->out[s->n - 1] = s->last;
        return true;
    }
    if (kind < LEVELS || (!s->rem && us % d->m0))
    {
        if (s->i >= s->n) return us < 0; // the last space is the idle time
        const int32_t a = us < 0 ? -s->t[s->i] : s->t[s->i];
        us = abs(us);
        if (!near(a, us)) return false;
        s->err += abs(a - us);
        s->sum += us;
        s->i++;
        return true;
    }
    for (int k = (abs(us) + d->m0 / 2) / d->m0; k > 0; k--)
    {
        if (!s->rem)
        {
            if (s->i >= s->n) return us < 0;
            const int32_t v = s->t[s->i], a = v > 0 ? v - d->s0 : d->s1 - v;
            if (us < 0 && v > 0 && !s->sum) return true; // the first level is not visible
            s->rem = (a + d->m0 / 2) / d->m0;
            const int32_t e = abs(a - s->rem * d->m0);
            if (s->rem < 1 || (e > (kind < NRZ ? d->m0 * 2 / 5 : d->m0 / 4) && a < 9 * d->m0)) return false;
            s->err += e;
        }
        if ((s->t[s->i] > 0) != (us > 0)) return false;
        s->sum += d->m0;
        if (!--s->rem) s->i++;
    }
    return true;
}

// One symbol: sends b or returns the received value, -1 = none
static int symbol(io_t *s, int b)
{
    const def_t *d = s->d;
    const int kind = d->flags & KIND, m = d->m0;
    if (kind >= LEVELS)
    {
        if (s->t)
        { // look at the level: biphase sends 1 as mark + space (BI10)
            const bool on = s->i < s->n && s->t[s->i] > 0 && !(kind == BI01 && !s->sum);
            b = on == (kind == BI10 || kind == NRZ);
        }
        const bool on = b == (kind == BI10 || kind == NRZ);
        return pulse(s, on ? m : -m) && (kind >= NRZ || pulse(s, on ? -m : m)) ? b : -1;
    }
    const int bits = kind == PULSE ? 1 : kind == MULTI2 ? 2 : 4;
    if (!s->t)
    {
        const int32_t mark = bits > 1 || !b ? m : d->m1, space = bits > 1 ? d->s0 + b * d->s1 : b ? d->s1 : d->s0;
        return pulse(s, mark) && pulse(s, -space) ? b : -1;
    }
    if (s->i >= s->n) return -1;
    const int32_t mark = s->t[s->i], longest = (d->s0 > d->s1 ? d->s0 : d->s1) * 7 / 5 + 200;
    const int32_t space = s->i + 1 < s->n ? -s->t[s->i + 1] : INT32_MAX;
    if (bits > 1)
    { // the sum of mark and space does not depend on the receiver
        const int32_t x = mark + (space < 10000 ? space : 10000) - m - d->s0 + d->s1 / 2;
        b = x < 0 ? -1 : x / d->s1;
        if (b < 0 || b >> bits || abs(x % d->s1 - d->s1 / 2) > d->s1 * 2 / 5 || !near(mark, m)) return -1;
        s->err += abs(x % d->s1 - d->s1 / 2);
        s->sum += m + d->s0 + b * d->s1;
        s->i += 2;
        return b;
    }
    const bool end = space > longest; // the last space goes over into the idle time: only the mark counts
    const int32_t e0 = abs(mark - m) + (end ? 0 : abs(space - d->s0)), e1 = abs(mark - d->m1) + (end ? 0 : abs(space - d->s1));
    b = e1 < e0; // a last space that cannot be seen counts as 0
    const int32_t full = b ? d->m1 + d->s1 : m + d->s0;
    if ((b ? e1 : e0) > full / 4 + 100) return -1;
    s->err += end ? 0 : abs(mark + space - full);
    s->sum += full;
    s->i += end ? 1 : 2;
    return b;
}

// n bits of an address, command or constant from bit "from"
static bool field(io_t *s, uint32_t *val, uint32_t *have, int n, int from, uint32_t inv)
{
    const int kind = s->d->flags & KIND, step = kind == MULTI2 ? 2 : kind == MULTI4 ? 4 : 1;
    const uint32_t mask = (n < 32 ? (1u << n) - 1 : UINT32_MAX) << from;
    uint32_t x = 0;
    for (int i = 0; i < n; i += step)
    {
        const int at = from + (s->d->flags & MSB ? n - step - i : i);
        const int b = symbol(s, ((*val ^ inv) >> at) & ((1 << step) - 1));
        if (b < 0) return false;
        x |= (uint32_t)b << at;
    }
    if (s->t)
    {
        x = (x ^ inv) & mask;
        if ((*have & mask) && (*val & mask) != x) return false;
        if (*have & mask) s->bonus += s->again ? 0 : 4 * n; // check bits
        *val |= x;
    }
    *have |= mask;
    return true;
}

// n data bits from the position "bit"; copy = they are known
static bool data(io_t *s, int n, bool copy, uint8_t inv)
{
    const int kind = s->d->flags & KIND, step = kind == MULTI2 ? 2 : kind == MULTI4 ? 4 : 1;
    if (s->bit + n > (s->t ? IR_DATA_MAX : s->v->len) * 8) return false;
    for (; n > 0; n -= step, s->bit += step)
    {
        uint8_t *p = &s->v->data[s->bit / 8];
        const int at = s->d->flags & MSB ? 8 - step - s->bit % 8 : s->bit % 8, mask = (1 << step) - 1;
        const int b = symbol(s, ((*p ^ inv) >> at) & mask);
        if (b < 0) return false;
        if (!s->t) continue;
        if (!copy) *p |= (b ^ (inv & mask)) << at;
        else if ((((*p ^ inv) >> at) & mask) != b) return false;
    }
    return true;
}

static int32_t word(const uint8_t *c) { return c[0] << 8 | c[1]; }

static bool run(io_t *s)
{
    const def_t *d = s->d;
    ir_proto_t *v = s->v;
    s->bit = 0;
    for (const uint8_t *c = d->prog; *c != O_END;)
    {
        const int op = *c++;
        const int n = c[0]; // the operand, or the next operation
        bool ok = true;
        switch (op)
        {
        case O_HDR:
            if (s->again && (d->flags & SHORT) &&
                (!s->t || s->i + 1 >= s->n || !near(s->t[s->i], d->hm) || !near(-s->t[s->i + 1], d->hs))) break;
            ok = pulse(s, d->hm) && pulse(s, -d->hs);
            break;
        case O_STOP: ok = pulse(s, d->m0); break;
        case O_MARK: ok = pulse(s, word(c)); c += 2; break;
        case O_SPACE: ok = pulse(s, -word(c)); c += 2; break;
        case O_GAP: ok = pulse(s, d->m0) && pulse(s, -word(c) * 2); c += 2; break;
        case O_COPY:
            if (!pulse(s, d->m0)) return false;
            s->bonus += s->again ? 120 : -60; // the copies are there / are missing
            if (s->t || s->again) return true; // received copies are compared by the caller
            s->again = true;
            for (int k = 1; k < n; k++)
                if (!pulse(s, -word(c + 1) * 2) || !run(s)) return false;
            return true;
        case O_DATA:
            if (n || v->len) ok = data(s, n ? n : v->len * 8 - s->bit, s->again, 0);
            else
            {
                const int32_t longest = (d->s0 > d->s1 ? d->s0 : d->s1) * 7 / 5 + 200;
                while (ok && s->i + 1 < s->n && -s->t[s->i + 1] <= longest) ok = data(s, 1, false, 0);
                ok = ok && s->bit >= DATA_MIN * 8 && !(s->bit & 7);
            }
            c++;
            break;
        case O_UART:
            for (;;)
            {
                uint32_t one = 1, zero = 0, x = s->bit / 8 < IR_DATA_MAX ? v->data[s->bit / 8] : 0, known = 0;
                if (!s->t && s->bit / 8 >= v->len) return pulse(s, d->m0);
                if (s->t) x = 0;
                if (!field(s, &one, &(uint32_t){1}, 1, 0, 0) || !field(s, &x, &known, 8, 0, 0)) return false;
                if (!field(s, &zero, &(uint32_t){1}, 1, 0, 0)) return false;
                if (s->t && !x && (s->rem || s->i >= s->n)) return s->bit >= 24; // stop mark and idle
                if (s->t && (s->bit / 8 >= IR_DATA_MAX || (s->again && v->data[s->bit / 8] != x))) return false;
                if (s->t) v->data[s->bit / 8] = x;
                s->bit += 8;
            }
        case O_SAME:
        case O_INV:
            s->bit -= n;
            ok = data(s, n, true, op == O_INV ? 0xff : 0);
            c++;
            break;
        case O_CONST: ok = field(s, &(uint32_t){c[1]}, &(uint32_t){UINT32_MAX}, n, 0, 0); c += 2; break;
        case O_TOGGLE:
        {
            uint32_t x = 0, x2 = 0;
            const int kind = d->flags & KIND;
            if (kind < LEVELS || n == 1) ok = field(s, &x, &x2, n, 0, 0);
            else // one bit of double length
            {
                const bool on = s->t && s->i < s->n && s->t[s->i] > 0;
                ok = pulse(s, on ? n * d->m0 : -n * d->m0) && pulse(s, on ? -n * d->m0 : n * d->m0);
            }
            c++;
            break;
        }
        case O_ADDR: case O_CMD: case O_NADDR: case O_NCMD:
        {
            const bool cmd = op == O_CMD || op == O_NCMD;
            ok = field(s, cmd ? &v->command : &v->address, &s->have[cmd], n, c[1], op >= O_NADDR ? UINT32_MAX : 0);
            c += 2;
            break;
        }
        case O_NEXT: ok = field(s, &(uint32_t){(v->command + n) & 0xff}, &(uint32_t){0xff}, 8, 0, 0); c++; break;
        default: // O_XADDR, O_YADDR
        {
            const uint8_t lo = v->address, same = op == O_XADDR ? ~lo : lo;
            uint32_t hi = !s->t && v->address >> 8 ? v->address >> 8 & 0xff : same, x = s->t ? 0 : hi, known = 0;
            if (s->again && s->t) x = v->address >> 8 ? v->address >> 8 : same, known = 0xff;
            ok = field(s, &x, &known, 8, 0, 0) && (x || same == 0); // 0 cannot be written as an address: another protocol
            if (s->t && x != same) v->address |= x << 8;
            else if (!s->again) s->bonus += 32;
            s->have[0] |= 0xff00;
        }
        }
        if (!ok) return false;
        if (*c == O_OPT)
        {
            c++;
            if (s->t && s->i >= s->n) return true;
        }
    }
    return true;
}

static const def_t *def(int id) { return id > 0 && id <= COUNT ? &DEFS[id - 1] : NULL; }

int ir_proto_find(const char *name, int len)
{
    for (int i = 0; i < COUNT; i++)
        if ((int)strlen(DEFS[i].name) == len && !strncasecmp(DEFS[i].name, name, len)) return i + 1;
    return 0;
}

const char *ir_proto_name(int id) { return def(id) ? def(id)->name : NULL; }

bool ir_proto_has_data(int id)
{
    const def_t *d = def(id);
    io_t s = { .d = d, .v = &(ir_proto_t){ .len = IR_DATA_MAX } };
    return d && (run(&s), !(s.have[0] | s.have[1]));
}

// Returns the number of timings, 0 = the fields do not fit the protocol
static int encode(const ir_proto_t *p, int32_t *out)
{
    const def_t *d = def(p->id);
    ir_proto_t v = *p;
    io_t s = { .d = d, .v = &v, .out = out };
    if (!d || p->repeat || p->len > IR_DATA_MAX || !run(&s)) return 0;
    if (p->len != (s.bit + 7) / 8 || (p->address & ~s.have[0]) || (p->command & ~s.have[1])) return 0;
    if (s.bit & 7 && p->data[s.bit / 8] & (d->flags & MSB ? 0xff >> (s.bit & 7) : 0xff << (s.bit & 7))) return 0;
    const int32_t gap = d->gap * 100 - (d->flags & PERIOD ? s.dur : 0);
    if (gap > 0) return pulse(&s, -gap) ? s.n : 0;
    return s.last < 0 ? s.n - 1 : s.n;
}

const char *ir_proto_check(const ir_proto_t *p) { return encode(p, NULL) ? NULL : "badCode"; }

const char *ir_proto_encode(const ir_proto_t *p, ir_code_t *out)
{
    const int n = encode(p, NULL);
    if (!n) return "badCode";
    int32_t *t = malloc(sizeof(int32_t) * (n + 1)); // + a last space that is dropped
    if (!t) return "noMemory";
    encode(p, t);
    out->timings = t;
    out->n = n;
    out->modulation = def(p->id)->mod * 100;
    return NULL;
}

// Returns the deviation in 1/1000, less for check bits; NO = another protocol
#define NO INT32_MAX
static int decode(const def_t *d, const int32_t *t, int n, ir_proto_t *v)
{
    memset(v, 0, sizeof(*v));
    v->id = d - DEFS + 1;
    io_t s = { .d = d, .v = v, .t = t, .n = n };
    if (((d->flags & KIND) >= NRZ && n < 9) || !run(&s)) return NO; // a few long levels can be anything
    v->len = (s.bit + 7) / 8;
    const uint32_t err = s.err, sum = s.sum;
    for (s.again = true;;)
    { // whatever follows must be the same frame or a repeat
        if (s.rem && t[s.i] > 0) return NO; // the last mark is too long
        if (s.i < n && t[s.i] < 0)
        {
            if (-t[s.i] < IDLE_US && s.i + 1 < n) return NO;
            s.i++;
        }
        s.rem = s.sum = 0;
        if (s.i >= n) break;
        if ((d->flags & NECREP) && n - s.i >= 3 && t[s.i] > 3000 && near(-t[s.i + 1], 2250) && near(t[s.i + 2], d->m0)) s.i += 3;
        else if (!run(&s) && s.i < n) return NO; // the last copy may be cut off
    }
    if (d->prog[1] == O_DATA && !d->prog[2]) s.bonus -= 60; // a fixed layout is better than any length
    return (int)(sum ? err * 1000ull / sum : 0) - s.bonus;
}

bool ir_proto_decode(const int32_t *t, int n, ir_proto_t *out)
{
    if ((n == 3 || n == 4) && near(t[0], 9000) && near(-t[1], 2250) && near(t[2], 562))
    {
        *out = (ir_proto_t){ .id = 1, .repeat = true };
        return true;
    }
    ir_proto_t v;
    int best = NO;
    for (int i = 0; i < COUNT && n > 5; i++)
    {
        const int e = decode(&DEFS[i], t, n, &v);
        if (e == NO || (best != NO && e + 20 >= best)) continue; // clearly better than an earlier one
        best = e;
        *out = v;
    }
    return best != NO;
}

uint32_t ir_proto_hash(const ir_proto_t *p)
{
    const uint8_t lo = p->address, hi = p->address >> 8;
    const def_t *d = def(p->id);
    ir_proto_t v = { .id = p->id, .address = p->address, .command = p->command };
    if (d && d->prog[1] == O_ADDR && p->address >> 16 == 0 && d->prog[4] >= O_XADDR && hi == (d->prog[4] == O_XADDR ? (uint8_t)~lo : lo)) v.address = lo;
    const uint32_t f[] = { v.id, v.address, v.command };
    const uint8_t *b = p->len ? p->data : (const uint8_t *)f;
    const bool turn = p->len && d && (d->flags & MSB);
    uint32_t h = 2166136261u;
    // Air conditioners differ little: only the bits on the air count, whichever of two similar protocols was found
    for (int i = p->len ? p->len : (int)sizeof(f); i > 0; i--, b++)
    {
        uint8_t x = *b;
        if (turn) x = (x * 0x0202020202ull & 0x010884422010ull) % 1023; // bits in reverse order
        h = (h ^ x) * 16777619u;
    }
    return h;
}
