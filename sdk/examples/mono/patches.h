/* A patch occupies 44 bytes. Time and LFO settings are logarithmic.
 * Oscillators use level %, octave, semitones, cents and pulse width %. */
#define SAW JT_WAVE_SAW
#define SQR JT_WAVE_SQUARE
#define TRI JT_WAVE_TRIANGLE
#define SIN JT_WAVE_SINE
#define SINE JT_LFO_SINE
#define TRIANGLE JT_LFO_TRIANGLE
#define STEP JT_LFO_RANDOM

typedef struct { int8_t v[PATCH_SIZE]; } patch_t;
static const struct { const char *name; patch_t patch; } factory[] = {
    /*              OSC 1          OSC 2             OSC 3          LFO rate pitch cut pwm
     *              cut res env   filter ADSR track mode     amp ADSR   drive noise velocity A/F   glide always priority multi */
    {"INIT", {{
        SAW,100,0,0,0,50, TRI,25,0,0,0,50, SIN,0,-1,0,0,50,       SINE,77,0,0,0,
        67,15,32,  8,59,42,51, 45,0,    12,60,92,48, 28,0,0,0,    0,0,LAST,0}}},
    {"ROUND BASS", {{
        TRI,96,0,0,0,50, SQR,37,0,0,2,48, SIN,62,-1,0,0,50,      SINE,74,0,0,0,
        45,21,35,  7,58,15,42, 60,0,    15,59,86,45, 40,0,10,8,   0,0,LAST,0}}},
    {"SUB", {{
        SIN,100,-1,0,0,50, TRI,15,0,0,0,50, SIN,10,-2,0,0,50,    SINE,68,0,0,0,
        43,0,12,  10,54,10,40, 85,0,    20,65,96,52, 20,0,0,0,    0,0,LAST,0}}},
    {"FAT SAW", {{
        SAW,84,0,0,0,50, SAW,71,0,0,-7,50, SAW,63,-1,0,5,50,     TRIANGLE,70,0,2,0,
        63,25,36, 14,66,45,60, 40,0,    19,62,90,55, 48,0,12,8,   12,0,LAST,0}}},
    {"RESO BASS", {{
        SQR,88,0,0,0,42, SAW,48,0,0,4,50, SIN,65,-1,0,0,50,      SINE,60,0,0,0,
        39,90,52,  4,62,11,53, 70,0,    10,67,84,49, 55,0,0,25,   16,0,LAST,1}}},
    {"ACID LEAD", {{
        SAW,98,0,0,0,50, SQR,32,0,0,0,30, TRI,0,-1,0,0,50,       SINE,79,0,0,0,
        49,105,70, 2,59,9,45, 55,0,     4,59,78,38, 74,1,5,18,    22,0,LAST,0}}},
    {"SOFT DRONE", {{
        TRI,92,0,0,0,50, SIN,74,0,7,3,50, SIN,58,-1,0,-2,50,     SINE,12,2,24,0,
        65,29,20, 85,93,76,92, 30,0,    78,86,94,89, 18,2,0,0,    20,1,LAST,0}}},
    {"DARK DRONE", {{
        SQR,70,-1,0,0,46, SAW,73,0,0,5,50, TRI,83,-1,0,-6,50,    TRIANGLE,5,3,28,52,
        52,65,-18, 78,90,61,94, 30,0,   73,83,100,92, 52,4,0,0,   25,1,LAST,0}}},
    {"DETUNED", {{
        SAW,82,0,0,0,50, SQR,58,0,0,12,47, SAW,70,0,0,-13,50,    TRIANGLE,33,1,12,25,
        74,32,18, 58,77,56,81, 38,0,    48,73,88,75, 24,0,0,0,    25,0,LAST,0}}},
    {"WARM TRI", {{
        TRI,100,0,0,0,50, TRI,60,0,0,4,50, SIN,31,1,0,0,50,      SINE,76,3,4,0,
        61,14,16, 32,74,38,75, 45,0,    34,66,87,68, 23,0,28,12,  0,0,LAST,0}}},
    {"PWM BASS", {{
        SQR,94,0,0,0,45, SQR,50,0,0,-4,53, SQR,46,-1,0,1,50,     TRIANGLE,41,0,3,64,
        53,36,40, 11,59,23,48, 55,0,    13,61,86,49, 32,0,0,10,   9,0,LAST,0}}},
    {"GLIDE LEAD", {{
        SAW,89,0,0,0,50, SQR,52,0,0,6,38, TRI,28,1,0,0,50,       SINE,79,8,2,19,
        78,42,31, 26,67,43,58, 60,0,    22,70,91,59, 38,0,14,6,   32,1,LAST,0}}},
    {"REED", {{
        SQR,96,0,0,0,20, TRI,48,1,0,-3,50, SIN,19,0,7,0,50,      SINE,79,6,7,9,
        72,62,21, 41,64,26,51, 78,0,    38,66,84,54, 26,8,25,10,  13,0,LAST,0}}},
    {"PLUCK", {{
        TRI,98,0,0,0,50, SAW,40,1,0,0,50, SQR,35,-1,0,0,50,      SINE,66,0,0,0,
        42,38,82,  0,52,0,50, 60,0,     2,64,18,51, 40,3,22,30,   0,0,LAST,1}}},
    {"FIFTH", {{
        SAW,86,0,0,0,50, SAW,61,0,7,-5,50, TRI,87,-1,0,2,50,     TRIANGLE,16,2,21,0,
        62,44,-26, 72,89,65,84, 45,0,   55,80,89,82, 40,1,0,0,    35,0,LAST,0}}},
    {"DUST", {{
        SQR,75,0,0,0,36, SIN,74,-1,0,0,50, TRI,45,0,0,7,50,      STEP,46,0,38,48,
        62,79,26, 68,90,70,89, 20,0,    61,81,94,84, 46,26,0,0,   54,1,LAST,0}}},
};
#define SLOTS ((int)(sizeof factory / sizeof factory[0]))
