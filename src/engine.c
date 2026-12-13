#include "engine.h"

#include <math.h>
#include <string.h>

static bool temp_valid(double t) { return !isnan(t) && t > 0.0 && t < 150.0; }

static double pick_sensor(int sensor, double cpu, double gpu)
{
    bool c = temp_valid(cpu), g = temp_valid(gpu);
    switch (sensor) {
    case CL_SENSOR_CPU: return c ? cpu : (g ? gpu : NAN);
    case CL_SENSOR_GPU: return g ? gpu : (c ? cpu : NAN);
    default:
        if (c && g) return cpu > gpu ? cpu : gpu;
        return c ? cpu : (g ? gpu : NAN);
    }
}

void cl_engine_reset_device(cl_engine_t *e)
{
    e->have_read = false;
    memset(e->read_raw, 0, sizeof(e->read_raw));
    memset(&e->read, 0, sizeof(e->read));
    e->have_sent = false;
    memset(e->sent_raw, 0, sizeof(e->sent_raw));
    e->polled_since_send = false;
    e->echo = 0;
    e->sw_confirmed = false;
    e->hw_streak = 0;
    e->adopt_streak = 0;
    e->bad_reads = 0;
}

void cl_engine_init(cl_engine_t *e, cl_config_t *cfg)
{
    memset(e, 0, sizeof(*e));
    e->cfg = cfg;
    for (int i = 0; i < CL_PRESET_COUNT; i++)
        cl_curve_preset(&e->presets[i], i);
    e->cpu = e->gpu = e->input = NAN;
    e->ema = e->anchor = NAN;
    e->last_sensor = cfg->sensor;
    e->no_temp_ticks = 0;
    e->target_rpm = 0;
    e->suspended = false;
    cl_engine_reset_device(e);
    cl_engine_update_target(e);
}

const cl_curve_t *cl_engine_curve(const cl_engine_t *e)
{
    switch (e->cfg->mode) {
    case CL_MODE_AUTO_LOW:  return &e->presets[CL_PRESET_LOW];
    case CL_MODE_AUTO_MED:  return &e->presets[CL_PRESET_MEDIUM];
    case CL_MODE_AUTO_HIGH: return &e->presets[CL_PRESET_HIGH];
    default:                return &e->cfg->curve;
    }
}

bool cl_engine_dial_mode(const cl_engine_t *e)
{
    return e->cfg->mode == CL_MODE_MANUAL && e->cfg->manual_dial;
}

void cl_engine_update_target(cl_engine_t *e)
{
    const cl_config_t *c = e->cfg;
    if (c->mode == CL_MODE_MANUAL) {
        e->target_rpm = cl_rpm_quantize(c->manual_rpm);
        return;
    }
    const cl_curve_t *cv = cl_engine_curve(e);
    if (e->no_temp_ticks >= CL_FAILSAFE_TICKS)
        e->target_rpm = cl_rpm_quantize(cl_curve_max_rpm(cv));
    else if (!isnan(e->anchor))
        e->target_rpm = cl_rpm_quantize(cl_curve_eval(cv, e->anchor));
    else
        e->target_rpm = 0;
}

void cl_engine_tick(cl_engine_t *e, double cpu, double gpu)
{
    const cl_config_t *c = e->cfg;
    e->cpu = cpu;
    e->gpu = gpu;
    if (c->sensor != e->last_sensor) { /* different input: start smoothing afresh */
        e->last_sensor = c->sensor;
        e->ema = e->anchor = NAN;
    }
    double t = pick_sensor(c->sensor, cpu, gpu);
    e->input = t;
    if (isnan(t)) {
        if (e->no_temp_ticks < 1000000)
            e->no_temp_ticks++;
    } else {
        e->no_temp_ticks = 0;
        e->ema = isnan(e->ema) ? t : e->ema + CL_TEMP_ALPHA * (t - e->ema);
    }
    if (!isnan(e->ema)) {
        if (!c->hysteresis || isnan(e->anchor) || fabs(e->ema - e->anchor) >= CL_HYST_C)
            e->anchor = e->ema;
    }
    cl_engine_update_target(e);
}

bool cl_engine_desired(cl_engine_t *e, uint8_t pkt[CL_PKT_LEN])
{
    const cl_config_t *c = e->cfg;
    cl_state_t s;
    cl_state_t sent;
    bool have_sent_state = e->have_sent && cl_decode(e->sent_raw, &sent);
    int speed;

    /* Never write before we have read the cooler once: the first read is what
     * preserves the user's existing lighting. Only if reads keep failing
     * (corrupt checksums) do we go ahead without it. */
    if (!e->have_read && e->bad_reads < 3)
        return false;

    if (cl_engine_dial_mode(e)) {
        /* the dial owns the speed: always echo what the cooler currently runs at */
        if (e->have_read) speed = e->read.speed;
        else if (have_sent_state) speed = sent.speed;
        else speed = cl_rpm_to_raw(&c->proto, c->manual_rpm);
        s.mode_ctl = (uint8_t)c->proto.mode_hw;
    } else {
        if (e->target_rpm > 0) speed = cl_rpm_to_raw(&c->proto, e->target_rpm);
        else if (e->have_read) speed = e->read.speed;
        else return false;
        s.mode_ctl = (uint8_t)c->proto.mode_sw;
    }
    bool on = c->power && !e->suspended;
    s.speed       = (uint8_t)speed;
    s.on_off      = (uint8_t)(on ? c->proto.power_on : c->proto.power_off);
    bool lights   = c->light_on && !e->suspended;
    s.light_on    = (uint8_t)(lights ? c->proto.light_on_bit : !c->proto.light_on_bit);
    s.light_mode  = (uint8_t)((c->proto.effect_base + c->light_effect) & 0x7F);
    s.light_color = (uint8_t)(c->proto.color_base + c->proto.color_code[c->light_color]);
    s.light_speed = (uint8_t)(c->proto.light_speed_reversed ? CL_LSPEED_MAX - c->light_speed : c->light_speed);
    s.light_power = (uint8_t)c->light_bright;
    cl_encode(&s, pkt);
    return true;
}

bool cl_engine_needs_send(const cl_engine_t *e, const uint8_t pkt[CL_PKT_LEN])
{
    if (!e->have_sent)
        return true;
    /* The cooler just reported the dial took over: don't re-take the fan (or send
     * anything else) until the next read confirms or denies it - except going off. */
    if (e->hw_streak > 0 && !e->suspended && !cl_engine_dial_mode(e))
        return false;
    if (cl_engine_dial_mode(e)) {
        /* speed moves with the dial; only a change of anything else needs a command */
        return e->sent_raw[0] != pkt[0] || memcmp(e->sent_raw + 2, pkt + 2, 5) != 0;
    }
    return memcmp(e->sent_raw, pkt, CL_PKT_LEN) != 0;
}

void cl_engine_mark_sent(cl_engine_t *e, const uint8_t pkt[CL_PKT_LEN])
{
    memcpy(e->sent_raw, pkt, CL_PKT_LEN);
    e->have_sent = true;
    e->polled_since_send = false;
    e->adopt_streak = 0; /* our own change: any pending button candidate is stale */
}

void cl_engine_set_suspended(cl_engine_t *e, bool s)
{
    e->suspended = s;
}

bool cl_engine_exit_packet(cl_engine_t *e, uint8_t pkt[CL_PKT_LEN])
{
    cl_config_t *c = e->cfg;
    int mode = c->mode, dial = c->manual_dial;
    bool susp = e->suspended;
    c->mode = CL_MODE_MANUAL;
    c->manual_dial = 1;
    e->suspended = false;
    bool ok = cl_engine_desired(e, pkt);
    c->mode = mode;
    c->manual_dial = dial;
    e->suspended = susp;
    return ok;
}

int cl_engine_device_rpm(const cl_engine_t *e)
{
    if (!e->have_read)
        return 0;
    return cl_raw_to_rpm(&e->cfg->proto, e->read.speed);
}

static bool lighting_equal(const cl_state_t *a, const cl_state_t *b)
{
    return a->on_off == b->on_off && a->light_on == b->light_on && a->light_mode == b->light_mode &&
           a->light_color == b->light_color && a->light_speed == b->light_speed && a->light_power == b->light_power;
}

/* Copies lighting/power values reported by the cooler into the settings where they are valid. */
static void adopt_fields(cl_config_t *c, const cl_state_t *s, bool adopt_power)
{
    int eff = (int)s->light_mode - c->proto.effect_base;
    int code = (int)s->light_color - c->proto.color_base;
    c->light_on = s->light_on == c->proto.light_on_bit ? 1 : 0;
    if (eff >= 0 && eff < CL_EFFECT_COUNT) c->light_effect = eff;
    for (int i = 0; i < CL_COLOR_COUNT; i++)
        if (c->proto.color_code[i] == code) { c->light_color = i; break; }
    if (s->light_speed <= CL_LSPEED_MAX)
        c->light_speed = c->proto.light_speed_reversed ? CL_LSPEED_MAX - s->light_speed : s->light_speed;
    if (s->light_power <= CL_BRIGHT_MAX) c->light_bright = s->light_power;
    if (adopt_power) {
        if (s->on_off == c->proto.power_on) c->power = 1;
        else if (s->on_off == c->proto.power_off) c->power = 0;
    }
}

unsigned cl_engine_on_read(cl_engine_t *e, const uint8_t raw[CL_PKT_LEN])
{
    cl_config_t *c = e->cfg;
    cl_state_t s;
    unsigned ev = 0;

    if (!cl_decode(raw, &s)) {
        if (e->bad_reads < 1000000)
            e->bad_reads++;
        return CL_EV_BAD_CHECKSUM;
    }
    e->bad_reads = 0;
    memcpy(e->read_raw, raw, CL_PKT_LEN);
    e->read = s;
    e->have_read = true;
    bool dev_sw = cl_reports_software(raw);

    if (!c->first_run_done) {
        /* First contact ever: keep the lighting the user already had on the cooler.
         * Values one past our 0-based lists reveal 1-based numbering. */
        if (c->proto.effect_base == 0 && s.light_mode == CL_EFFECT_COUNT) c->proto.effect_base = 1;
        if (c->proto.color_base == 0 && s.light_color == CL_COLOR_COUNT) c->proto.color_base = 1;
        adopt_fields(c, &s, false);
        c->first_run_done = 1;
        ev |= CL_EV_CONFIG_CHANGED;
    }

    /* Learning the dial range: the app has handed the fan to the dial (Manual, cooler
     * dial), so byte1 is whatever the dial is set to. Record it from every reply: byte0
     * is not a reliable "dial" flag (a real V12 Ultra always reports 0x88). */
    if (e->calibrating) {
        if (e->cal_min < 0 || s.speed < e->cal_min) e->cal_min = s.speed;
        if (e->cal_max < 0 || s.speed > e->cal_max) e->cal_max = s.speed;
    }

    if (cl_engine_dial_mode(e)) {
        /* dial in control: follow it so the slider starts there if the user switches back */
        int rpm = cl_raw_to_rpm(&c->proto, s.speed);
        if (rpm >= CL_RPM_MIN && rpm != c->manual_rpm) {
            c->manual_rpm = rpm;
            ev |= CL_EV_CONFIG_CHANGED;
        }
    }

    if (!e->have_sent || e->suspended)
        return ev;

    cl_state_t sent;
    if (!cl_decode(e->sent_raw, &sent))
        return ev;
    bool sent_sw = sent.mode_ctl == (uint8_t)c->proto.mode_sw && !cl_engine_dial_mode(e);

    if (!e->polled_since_send) {
        /* first read-back after a command: learn how the cooler echoes */
        e->polled_since_send = true;
        if (lighting_equal(&s, &sent)) e->echo = 1;
        else if (e->echo == 0) e->echo = -1;
        if (sent_sw && dev_sw)
            e->sw_confirmed = true;
    }

    /* Dial takeover: we asked for software control (and the cooler confirmed it
     * before), but now it reports dial control -> someone turned the dial. */
    if (sent_sw && e->sw_confirmed && !dev_sw) {
        if (++e->hw_streak >= 2) {
            e->hw_streak = 0;
            c->mode = CL_MODE_MANUAL;
            c->manual_dial = 1;
            int rpm = cl_raw_to_rpm(&c->proto, s.speed);
            if (rpm >= CL_RPM_MIN)
                c->manual_rpm = rpm;
            cl_engine_update_target(e);
            /* The cooler already switched itself to the dial: record its state as what
             * it has, so no command (with a possibly stale speed) is sent for this. */
            cl_state_t now_state = s;
            now_state.mode_ctl = (uint8_t)c->proto.mode_hw;
            cl_encode(&now_state, e->sent_raw);
            sent = now_state;
            ev |= CL_EV_DIAL_TAKEOVER | CL_EV_CONFIG_CHANGED;
        }
    } else {
        e->hw_streak = 0;
    }

    /* Hardware buttons changed lighting / power: adopt once seen twice in a row,
     * and only when the cooler's read-back is known to mirror our commands. */
    if (e->echo == 1 && !lighting_equal(&s, &sent)) {
        if (e->adopt_streak > 0 && lighting_equal(&s, &e->adopt_cand)) {
            e->adopt_streak++;
        } else {
            e->adopt_cand = s;
            e->adopt_streak = 1;
        }
        if (e->adopt_streak >= 2) {
            e->adopt_streak = 0;
            adopt_fields(c, &s, true);
            /* the cooler already has these values: record them as sent so we don't echo
             * them back; anything we could not adopt differs and gets re-sent */
            sent.on_off = s.on_off;
            sent.light_on = s.light_on;
            sent.light_mode = s.light_mode;
            sent.light_color = s.light_color;
            sent.light_speed = s.light_speed;
            sent.light_power = s.light_power;
            cl_encode(&sent, e->sent_raw);
            ev |= CL_EV_ADOPTED | CL_EV_CONFIG_CHANGED;
        }
    } else {
        e->adopt_streak = 0;
    }
    return ev;
}

void cl_engine_cal_start(cl_engine_t *e)
{
    e->calibrating = true;
    e->cal_min = e->cal_max = -1;
}

bool cl_engine_cal_finish(cl_engine_t *e)
{
    bool ok = e->calibrating && e->cal_min >= 0 && e->cal_max >= e->cal_min + 3;
    e->calibrating = false;
    if (ok) {
        e->cfg->proto.raw_min = e->cal_min;
        e->cfg->proto.raw_max = e->cal_max;
        cl_proto_sanitize(&e->cfg->proto);
    }
    return ok;
}
