/* Updraft - control engine (portable C, no OS calls).
 * Turns temperatures + cooler read-backs into the packet the cooler should have. */
#ifndef CL_ENGINE_H
#define CL_ENGINE_H

#include "config.h"
#include "protocol.h"

#define CL_TEMP_ALPHA      0.25 /* EMA weight per 1 s tick (~3.5 s time constant)      */
#define CL_HYST_C          3.0  /* original app: "no change while within +/-3 C"       */
#define CL_FAILSAFE_TICKS  5    /* no sensor for 5 ticks -> run at the curve's maximum  */

/* events returned by cl_engine_on_read() */
#define CL_EV_CONFIG_CHANGED 0x01u /* settings changed: save + refresh UI           */
#define CL_EV_DIAL_TAKEOVER  0x02u /* cooler dial was turned: switched to manual    */
#define CL_EV_ADOPTED        0x04u /* cooler buttons changed lighting / power       */
#define CL_EV_BAD_CHECKSUM   0x08u

typedef struct {
    cl_config_t *cfg;
    cl_curve_t presets[CL_PRESET_COUNT];
    /* temperatures */
    double cpu, gpu, input; /* NAN when unavailable */
    double ema, anchor;
    int last_sensor;
    int no_temp_ticks;
    int target_rpm;         /* quantised; 0 = not known yet */
    bool suspended;         /* PC sleeping / shutting down -> cooler off */
    /* device */
    bool have_read;
    uint8_t read_raw[CL_PKT_LEN];
    cl_state_t read;
    bool have_sent;
    uint8_t sent_raw[CL_PKT_LEN];
    bool polled_since_send;
    int echo;               /* 0 unknown, 1 read-back mirrors what we send, -1 it does not */
    bool sw_confirmed;      /* cooler reported software control after we asked for it */
    int hw_streak;
    cl_state_t adopt_cand;
    int adopt_streak;
    int bad_reads;
    /* dial calibration */
    bool calibrating;
    int cal_min, cal_max;
} cl_engine_t;

void cl_engine_init(cl_engine_t *e, cl_config_t *cfg);
void cl_engine_reset_device(cl_engine_t *e);       /* call on connect / disconnect */
void cl_engine_tick(cl_engine_t *e, double cpu_c, double gpu_c);
void cl_engine_update_target(cl_engine_t *e);      /* call after settings change */
const cl_curve_t *cl_engine_curve(const cl_engine_t *e); /* curve in use (preset or custom) */
bool cl_engine_dial_mode(const cl_engine_t *e);

/* Builds the packet the cooler should have. false = not enough information yet. */
bool cl_engine_desired(cl_engine_t *e, uint8_t pkt[CL_PKT_LEN]);
bool cl_engine_needs_send(const cl_engine_t *e, const uint8_t pkt[CL_PKT_LEN]);
void cl_engine_mark_sent(cl_engine_t *e, const uint8_t pkt[CL_PKT_LEN]);
unsigned cl_engine_on_read(cl_engine_t *e, const uint8_t raw[CL_PKT_LEN]);
void cl_engine_set_suspended(cl_engine_t *e, bool s);
/* Packet sent when the app exits: hands the fan back to the cooler's dial. */
bool cl_engine_exit_packet(cl_engine_t *e, uint8_t pkt[CL_PKT_LEN]);

/* Cooler fan speed as last reported (rpm, 0 if unknown). */
int  cl_engine_device_rpm(const cl_engine_t *e);

void cl_engine_cal_start(cl_engine_t *e);
/* Stores the learned dial range into cfg->proto. Returns false if the range is unusable. */
bool cl_engine_cal_finish(cl_engine_t *e);

#endif
