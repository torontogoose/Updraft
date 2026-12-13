/* Updraft - fan curves and rpm <-> raw speed conversion (portable C). */
#ifndef CL_CURVE_H
#define CL_CURVE_H

#include <stdbool.h>

#define CL_CURVE_MAX   8
#define CL_CURVE_MIN   2
#define CL_RPM_MIN     300    /* cooler range per the llano manual: 300-2800 rpm, */
#define CL_RPM_MAX     2800   /* 100 rpm per step                                 */
#define CL_RPM_STEP    100
#define CL_TEMP_LO     20     /* editable temperature range, deg C */
#define CL_TEMP_HI     105

typedef struct {
    int n;
    int temp[CL_CURVE_MAX]; /* strictly increasing, CL_TEMP_LO..CL_TEMP_HI */
    int rpm[CL_CURVE_MAX];  /* CL_RPM_MIN..CL_RPM_MAX                       */
} cl_curve_t;

enum { CL_PRESET_LOW, CL_PRESET_MEDIUM, CL_PRESET_HIGH, CL_PRESET_COUNT };

/* Raw value mapping (all adjustable in the config file). */
typedef struct {
    int mode_sw;     /* byte0 value that gives the app control of the fan    */
    int mode_hw;     /* byte0 value that hands control back to the dial      */
    int raw_min;     /* raw speed value for CL_RPM_MIN                        */
    int raw_max;     /* raw speed value for CL_RPM_MAX                        */
    int effect_base; /* raw value of the first light effect                   */
    int color_base;  /* raw value of the first color                          */
    int power_on;    /* byte2 value for "on"                                  */
    int power_off;   /* byte2 value for "off"                                 */
    int light_on_bit;  /* byte3 bit 7 value that means "lights on"            */
    int color_code[5]; /* device code (before color_base) for red, green, blue, purple, orange */
    int light_speed_reversed; /* 1: the device's effect speed 0 is the fastest (slider is mirrored) */
} cl_proto_t;

void cl_proto_defaults(cl_proto_t *p);
void cl_proto_sanitize(cl_proto_t *p);

int  cl_rpm_quantize(int rpm);                    /* clamp + round to 100 rpm */
int  cl_rpm_to_raw(const cl_proto_t *p, int rpm); /* 0..255 */
int  cl_raw_to_rpm(const cl_proto_t *p, int raw); /* 0..CL_RPM_MAX, multiple of 100 */

void cl_curve_preset(cl_curve_t *c, int preset);
void cl_curve_sanitize(cl_curve_t *c);            /* makes any input valid */
int  cl_curve_eval(const cl_curve_t *c, double temp_c); /* rpm, not quantized */
int  cl_curve_max_rpm(const cl_curve_t *c);
bool cl_curve_parse(const char *s, cl_curve_t *c);     /* "40:300,60:1200,..." */
int  cl_curve_format(const cl_curve_t *c, char *buf, int cap);
bool cl_curve_equal(const cl_curve_t *a, const cl_curve_t *b);

#endif
