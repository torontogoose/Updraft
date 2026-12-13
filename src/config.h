/* Updraft - settings model and INI (de)serialisation (portable C). */
#ifndef CL_CONFIG_H
#define CL_CONFIG_H

#include "curve.h"

enum { CL_MODE_AUTO_LOW, CL_MODE_AUTO_MED, CL_MODE_AUTO_HIGH, CL_MODE_MANUAL, CL_MODE_CURVE, CL_MODE_COUNT };
enum { CL_SENSOR_MAX, CL_SENSOR_CPU, CL_SENSOR_GPU, CL_SENSOR_COUNT };

#define CL_EFFECT_COUNT 4   /* Solid, Breathing, Gradient, Chase  */
#define CL_COLOR_COUNT  5   /* Red, Green, Blue, Purple, Orange    */
#define CL_LSPEED_MAX   10
#define CL_BRIGHT_MAX   100

typedef struct {
    /* fan */
    int mode;
    int manual_rpm;
    int manual_dial;   /* 1 = the cooler's own dial controls the fan */
    int sensor;
    int hysteresis;    /* 1 = keep speed while temperature stays within +/-3 C */
    cl_curve_t curve;
    /* lighting */
    int light_on;
    int light_effect;  /* 0..CL_EFFECT_COUNT-1 */
    int light_color;   /* 0..CL_COLOR_COUNT-1  */
    int light_speed;   /* 0..10  */
    int light_bright;  /* 0..100 */
    /* cooler */
    int power;         /* desired cooler power while the PC is awake */
    int off_on_sleep;  /* turn the cooler off on sleep / shutdown / logoff */
    /* device selection (0 = auto-detect) */
    unsigned vid, pid;
    cl_proto_t proto;
    /* bookkeeping */
    int first_run_done;
} cl_config_t;

void cl_config_defaults(cl_config_t *c);
void cl_config_sanitize(cl_config_t *c);
#define CL_CFG_MIGRATED 0x01 /* cl_config_parse: settings from an older version were updated */

/* Parses INI text (need not be NUL-terminated). Unknown keys are ignored,
 * bad values keep the defaults. Always leaves *c valid. Returns CL_CFG_* flags. */
int  cl_config_parse(cl_config_t *c, const char *text, int len);
/* Writes INI text; returns length written (excluding NUL) or -1 if cap is too small. */
int  cl_config_write(const cl_config_t *c, char *buf, int cap);

const char *cl_mode_key(int mode);

#endif
