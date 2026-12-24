/**
 *
 *  Copyright (C) 2026 mxvisor
 *
 *  Permission is hereby granted, free of charge, to any person obtaining a copy of
 *  this software and associated documentation files (the "Software"), to deal in
 *  the Software without restriction, including without limitation the rights to
 *  use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
 *  of the Software, and to permit persons to whom the Software is furnished to do
 *  so, subject to the following conditions:
 *
 *  The above copyright notice and this permission notice shall be included in all
 *  copies or substantial portions of the Software.
 *
 *  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 *  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 *  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 *  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 *  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 *  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 *  SOFTWARE.
 *
 */

/* The gyroscope as a pointer (Game_gyro.c).
 *
 * Computes absolute pointer offset relative to the touch calibration pose
 * (q_ref), fusing SDL_SENSOR_GYRO with SDL_SENSOR_ACCEL gravity correction
 * to prevent drift when returning the device to the initial pose.
 *
 * On Android the sensors are read past SDL (gyro_reader), on a thread of their
 * own: 200 readings a second with the times they were made at.  SDL asks for
 * 60, gives them no time and passes them through its one queue of events,
 * where the main thread, which takes any event (core/Game_eventloop.c), took
 * one in five of them.  SDL's sensors are the way of the other hosts, and
 * Android's if the thread could not open the gyroscope. */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <SDL.h>
#if defined(__ANDROID__)
#include <time.h>
#include <android/looper.h>
#include <android/sensor.h>
#endif

#include "Game_gyro.h"
#include "Game_osd.h"
#include "touchgamepad.h"
#include "Game_hooks.h"

#define GRAVITY_MS2         9.81
/* No dead zone on the angle: it only acted near the calibration pose, and
 * with a calibration on each call of the mouse's function 4 it ate slow
 * turns. */
/* The weights below are per second, not per step (1 - exp(-rate * seconds)):
 * the pump's rate varies with the device and the loop, and a per-step
 * constant would pull the estimate with a different speed on each of them. */
/* A weak pull is enough against the bias (0.002 rad/s leaves ~0.2 degree);
 * a strong one (2.5/s) let the hand's own acceleration move the pointer. */
#define ACCEL_RATE          0.5    /* 1/s: gravity correction's weight */
#define ACCEL_GATE          0.5    /* m/s^2: | |a| - g | above it, no correction */
/* A fast turn keeps |a| near g while adding centripetal/tangential parts:
 * between these speeds the gravity correction fades out, so a quick swing
 * is not pulled toward a false gravity. */
#define ACCEL_TRUST_MIN_RAD 1.0    /* rad/s: the accel is fully trusted below */
#define ACCEL_TRUST_MAX_RAD 2.0    /* rad/s: not trusted at all above */
/* The pull moves the pointer, so it is kept out of sight: while the estimate
 * is near the gravity it turns by no more than a small part of the device's own
 * turn, and only a tilt that is really off (the bias, a swing) gets the whole
 * rate.  At rest (a table) nothing is aimed and the rate is whole too. */
#define ACCEL_HIDE_TURN     0.03   /* of the turn's speed */
#define ACCEL_HIDE_MIN      0.001  /* rad/s: with no turn at all */
#define ACCEL_HIDE_BELOW    0.0175 /* rad (1 degree): the error up to which it holds */
#define ACCEL_HIDE_ABOVE    0.0525 /* rad (3 degrees): the whole rate from here */
/* The gyro's zero (bias) is what the device reads at rest: the system has
 * taken most of it out of the readings already (Android calibrates its
 * gyroscope), what is left is learned only while the device lies still.  A
 * hand is never that still, and its slow steady turn looks as a zero does: with
 * limits that let a hand in, slow aiming was learned as the zero, slowed down
 * and crept back after it.  So the limits are a table's, and BIAS_WINDOWS
 * windows in a row have to agree. */
#define BIAS_WINDOW         0.5    /* s: the window */
#define BIAS_WINDOWS        4      /* the windows in a row that give the zero */
#define BIAS_STILL_STD      0.01   /* rad/s: the gyro's scatter in one, each axis */
#define BIAS_ACCEL_STD      0.1    /* m/s^2: the accelerometer's scatter, each axis */
#define BIAS_AGREE          0.003  /* rad/s: a window's mean from the ones before it */
#define BIAS_LIMIT          0.03   /* rad/s: a larger mean is a turn, each axis */
#define TILT_WAIT           7.5    /* s: for the first gravity, then the pose is taken as held */
#define GYRO_READINGS       32     /* the readings a pump takes at most */

typedef struct {
    double x, y, z;
} GyroVec3;

typedef struct {
    double w, x, y, z;
} GyroQuat;

static SDL_atomic_t gyro_wanted;        /* the mod: the panel's and the cfg's */
static SDL_atomic_t gyro_open;          /* the pump's: sensors are open */
static SDL_atomic_t gyro_speed = { 5 }; /* Gyro_Mouse_Speed */
static SDL_SpinLock gyro_lock;

/* Absolute offset relative to calibration pose (in screen-width units) */
static double gyro_abs_x, gyro_abs_y;
static int has_ref;

/* Sensor fusion state */
static GyroQuat q_est = { 1.0, 0.0, 0.0, 0.0 };
static GyroQuat q_ref = { 1.0, 0.0, 0.0, 0.0 };
static GyroVec3 gyro_bias = { 0.0, 0.0, 0.0 };
/* the windows of rest in a row so far: their number and the sum of the means */
static int rest_windows;
static double rest_sum[3];
static int at_rest;                     /* the last window was one of rest */
/* the window: sums of the readings */
static double bias_time;
static int bias_n, bias_an;
static double bias_s[3], bias_ss[3], bias_as[3], bias_ass[3];
/* the pump's time not yet given to a reading (none came since) */
static double gyro_pending;
static int tilt_done;                   /* the tilt is known from the accel */
static double tilt_wait;                /* s waited for its first reading */

/* the pump's own */
static SDL_Sensor *gyro_sensor;
static SDL_Sensor *accel_sensor;
static int gyro_failed;                 /* no sensor: not looked for again */
static Uint64 gyro_last;
#if defined(__ANDROID__)
/* The most an app may ask for with no permission of its own (Android 12) */
#define READER_PERIOD_US    5000
static SDL_Thread *reader_thread;
static SDL_atomic_t reader_stop, reader_failed;
#endif
#ifdef GYRO_DEBUG
/* only for a debug build (-DGYRO_DEBUG): the counts the debug print's rates */
static unsigned dbg_pumps, dbg_readings;
static double dbg_reading_time;         /* s: when the last reading was made (Android) */
static double dbg_age_sum;              /* of the reading at each Game_GyroTake */
static unsigned dbg_age_n;
#endif

static double clampd(double v, double lo, double hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static GyroQuat quat_identity(void)
{
    GyroQuat q = { 1.0, 0.0, 0.0, 0.0 };
    return q;
}

static GyroQuat quat_normalize(GyroQuat q)
{
    double n = sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
    if (n < 1e-12) return quat_identity();
    double inv = 1.0 / n;
    q.w *= inv;
    q.x *= inv;
    q.y *= inv;
    q.z *= inv;
    return q;
}

static GyroQuat quat_conjugate(GyroQuat q)
{
    GyroQuat c = { q.w, -q.x, -q.y, -q.z };
    return c;
}

static GyroQuat quat_mul(GyroQuat a, GyroQuat b)
{
    GyroQuat r;
    r.w = a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z;
    r.x = a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y;
    r.y = a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x;
    r.z = a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w;
    return r;
}

/* the same turn as q, t times its angle (0 <= t <= 1) */
static GyroQuat quat_scale(GyroQuat q, double t)
{
    q = quat_normalize(q);
    if (q.w < 0.0)
    {
        q.w = -q.w; q.x = -q.x; q.y = -q.y; q.z = -q.z;
    }
    double s = sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
    if (s < 1e-12) return quat_identity();
    double half = atan2(s, q.w) * t;
    double k = sin(half) / s;
    GyroQuat r = { cos(half), q.x * k, q.y * k, q.z * k };
    return r;
}

static GyroVec3 rotate_vec_by_inv_quat(GyroQuat q, GyroVec3 v)
{
    GyroQuat q_inv = quat_conjugate(quat_normalize(q));
    GyroQuat p = { 0.0, v.x, v.y, v.z };
    GyroQuat res = quat_mul(quat_mul(q_inv, p), q);
    GyroVec3 out = { res.x, res.y, res.z };
    return out;
}

/* The same rotation, the other way round: q * v * q^-1 */
static GyroVec3 rotate_vec_by_quat(GyroQuat q, GyroVec3 v)
{
    GyroQuat q_inv = quat_conjugate(quat_normalize(q));
    GyroQuat p = { 0.0, v.x, v.y, v.z };
    GyroQuat res = quat_mul(quat_mul(q, p), q_inv);
    GyroVec3 out = { res.x, res.y, res.z };
    return out;
}

static GyroVec3 vec_cross(GyroVec3 a, GyroVec3 b)
{
    GyroVec3 r = {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    };
    return r;
}

static double vec_dot(GyroVec3 a, GyroVec3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static GyroQuat quat_from_to_vec(GyroVec3 from, GyroVec3 to)
{
    double lf = sqrt(from.x * from.x + from.y * from.y + from.z * from.z);
    double lt = sqrt(to.x * to.x + to.y * to.y + to.z * to.z);
    if (lf < 1e-9 || lt < 1e-9) return quat_identity();

    from.x /= lf; from.y /= lf; from.z /= lf;
    to.x   /= lt; to.y   /= lt; to.z   /= lt;

    double dot = clampd(from.x * to.x + from.y * to.y + from.z * to.z, -1.0, 1.0);
    if (dot > 0.999999) return quat_identity();
    if (dot < -0.999999)
    {
        GyroVec3 axis = { 1.0, 0.0, 0.0 };
        if (fabs(from.x) > 0.9)
        {
            axis.x = 0.0;
            axis.y = 1.0;
        }
        double cx = from.y * axis.z - from.z * axis.y;
        double cy = from.z * axis.x - from.x * axis.z;
        double cz = from.x * axis.y - from.y * axis.x;
        double cl = sqrt(cx * cx + cy * cy + cz * cz);
        GyroQuat q = { 0.0, cx / cl, cy / cl, cz / cl };
        return q;
    }

    GyroVec3 c = {
        from.y * to.z - from.z * to.y,
        from.z * to.x - from.x * to.z,
        from.x * to.y - from.y * to.x
    };
    GyroQuat q = { 1.0 + dot, c.x, c.y, c.z };
    return quat_normalize(q);
}

static GyroQuat integrate_gyro(GyroQuat q, GyroVec3 omega, double dt)
{
    double wx = omega.x * dt;
    double wy = omega.y * dt;
    double wz = omega.z * dt;
    double angle = sqrt(wx * wx + wy * wy + wz * wz);
    if (angle < 1e-12) return quat_normalize(q);

    double half = 0.5 * angle;
    double s = sin(half) / angle;
    GyroQuat dq = { cos(half), wx * s, wy * s, wz * s };
    return quat_normalize(quat_mul(q, dq));
}

static void window_restart(void)
{
    bias_time = 0.0;
    bias_n = bias_an = 0;
    for (int i = 0; i < 3; i++) bias_s[i] = bias_ss[i] = bias_as[i] = bias_ass[i] = 0.0;
}

static void bias_restart(void)
{
    window_restart();
    rest_windows = 0;
    at_rest = 0;
}

/* The gyro's zero from the windows of rest (BIAS_WINDOW) */
static void bias_window(const float *g, const float *a, double seconds)
{
    double mean[3], scatter[3], accel_scatter[3];
    int agree;

    for (int i = 0; i < 3; i++)
    {
        bias_s[i] += g[i];
        bias_ss[i] += (double)g[i] * g[i];
    }
    bias_n++;
    if (a != NULL)
    {
        for (int i = 0; i < 3; i++)
        {
            bias_as[i] += a[i];
            bias_ass[i] += (double)a[i] * a[i];
        }
        bias_an++;
    }
    bias_time += seconds;
    if (bias_time < BIAS_WINDOW) return;

    at_rest = bias_n >= 8;  /* fewer readings are too few to judge */
    for (int i = 0; i < 3; i++)
    {
        const double am = bias_an > 0 ? bias_as[i] / bias_an : 0.0;

        mean[i] = bias_s[i] / bias_n;
        scatter[i] = sqrt(fmax(bias_ss[i] / bias_n - mean[i] * mean[i], 0.0));
        accel_scatter[i] = bias_an > 0 ? sqrt(fmax(bias_ass[i] / bias_an - am * am, 0.0)) : 0.0;
        if (scatter[i] > BIAS_STILL_STD || accel_scatter[i] > BIAS_ACCEL_STD || fabs(mean[i]) > BIAS_LIMIT) at_rest = 0;
    }
#ifdef GYRO_DEBUG
    fprintf(stderr, "GYRO window n=%d mean=%.5f %.5f %.5f std=%.5f %.5f %.5f accel std=%.4f %.4f %.4f rest=%d\n", bias_n,
            mean[0], mean[1], mean[2], scatter[0], scatter[1], scatter[2],
            accel_scatter[0], accel_scatter[1], accel_scatter[2], at_rest);
#endif
    window_restart();

    agree = at_rest && rest_windows > 0;
    for (int i = 0; agree && i < 3; i++)
    {
        if (fabs(mean[i] - rest_sum[i] / rest_windows) > BIAS_AGREE) agree = 0;
    }
    if (!agree) rest_windows = 0;
    if (!at_rest) return;
    for (int i = 0; i < 3; i++) rest_sum[i] = (rest_windows > 0 ? rest_sum[i] : 0.0) + mean[i];
    if (++rest_windows < BIAS_WINDOWS) return;

    gyro_bias.x = rest_sum[0] / rest_windows;
    gyro_bias.y = rest_sum[1] / rest_windows;
    gyro_bias.z = rest_sum[2] / rest_windows;
    rest_windows = 0;
#ifdef GYRO_DEBUG
    fprintf(stderr, "GYRO bias %.5f %.5f %.5f\n", gyro_bias.x, gyro_bias.y, gyro_bias.z);
#endif
}

/* The share of the gravity's error (rad) corrected in a step of seconds, at
 * most: factor, less while the pull would be seen (ACCEL_HIDE_TURN) */
static double hide_pull(double factor, double error, double turn, double seconds)
{
    const double hidden = (ACCEL_HIDE_TURN * turn + ACCEL_HIDE_MIN) * seconds;
    double whole;

    if (at_rest || factor * error <= hidden) return factor;
    whole = clampd((error - ACCEL_HIDE_BELOW) / (ACCEL_HIDE_ABOVE - ACCEL_HIDE_BELOW), 0.0, 1.0);
    return whole * factor + (1.0 - whole) * hidden / error;
}

/* Call on touch/pointer down to set current pose as zero offset */
void Game_GyroCalibrate(void)
{
    SDL_AtomicLock(&gyro_lock);
    q_ref = quat_normalize(q_est);
    has_ref = 1;
    gyro_abs_x = 0.0;
    gyro_abs_y = 0.0;
    SDL_AtomicUnlock(&gyro_lock);
}

int Game_GyroConfig(const char *key, const char *value)
{
    if (strcasecmp(key, "Gyro_Mouse") == 0)
    {
        if (strcasecmp(value, "on") == 0) SDL_AtomicSet(&gyro_wanted, 1);
        else if (strcasecmp(value, "off") == 0) SDL_AtomicSet(&gyro_wanted, 0);
        return 1;
    }
    if (strcasecmp(key, "Gyro_Mouse_Speed") == 0)
    {
        const int speed = atoi(value);
        if (speed >= 1 && speed <= 9) SDL_AtomicSet(&gyro_speed, speed);
        return 1;
    }
    return 0;
}

/* The fusion begins anew: the pose of the first readings is the start */
static void fusion_open(void)
{
    SDL_AtomicLock(&gyro_lock);
    q_est = quat_identity();
    q_ref = quat_identity();
    /* gyro_bias is kept: the device is the same and so is
     * its temperature, so a mod's off/on keeps the learned zero (only the
     * first run starts from none) */
    has_ref = 0;
    SDL_AtomicUnlock(&gyro_lock);
    tilt_done = 0;
    tilt_wait = 0.0;
    bias_restart();
    SDL_AtomicSet(&gyro_open, 1);
}

static void fusion_close(void)
{
    SDL_AtomicSet(&gyro_open, 0);
    SDL_AtomicLock(&gyro_lock);
    gyro_abs_x = gyro_abs_y = 0.0;
    has_ref = 0;
    SDL_AtomicUnlock(&gyro_lock);
}

static void gyro_close(void)
{
    if (gyro_sensor != NULL) SDL_SensorClose(gyro_sensor);
    if (accel_sensor != NULL) SDL_SensorClose(accel_sensor);
    gyro_sensor = NULL;
    accel_sensor = NULL;
    SDL_EventState(SDL_SENSORUPDATE, SDL_IGNORE);
    SDL_FlushEvent(SDL_SENSORUPDATE);
    gyro_pending = 0.0;
    fusion_close();
    SDL_QuitSubSystem(SDL_INIT_SENSOR);
}

static void gyro_start(void)
{
    int index;

    if (SDL_InitSubSystem(SDL_INIT_SENSOR) != 0)
    {
        fprintf(stderr, "Gyro_Mouse: SDL: %s\n", SDL_GetError());
        gyro_failed = 1;
        return;
    }
    /* the readings come as events, all of them; SDL's pump no longer reads
     * the sensors (its update on another thread would put them in the
     * game's queue), Game_GyroPump does and takes them out at once */
    SDL_SetHint(SDL_HINT_AUTO_UPDATE_SENSORS, "0");
    SDL_EventState(SDL_SENSORUPDATE, SDL_ENABLE);

    for (index = 0; index < SDL_NumSensors(); index++)
    {
        SDL_SensorType type = SDL_SensorGetDeviceType(index);
        if (type == SDL_SENSOR_GYRO && gyro_sensor == NULL)
        {
            gyro_sensor = SDL_SensorOpen(index);
        }
        else if (type == SDL_SENSOR_ACCEL && accel_sensor == NULL)
        {
            accel_sensor = SDL_SensorOpen(index);
        }
    }

    if (gyro_sensor == NULL)
    {
        fprintf(stderr, "Gyro_Mouse: no gyroscope\n");
        if (accel_sensor != NULL)
        {
            SDL_SensorClose(accel_sensor);
            accel_sensor = NULL;
        }
        SDL_QuitSubSystem(SDL_INIT_SENSOR);
        gyro_failed = 1;
        return;
    }

    fprintf(stderr, "Gyro_Mouse: gyro=%s, accel=%s\n",
            SDL_SensorGetName(gyro_sensor),
            accel_sensor != NULL ? SDL_SensorGetName(accel_sensor) : "none");

    gyro_last = SDL_GetPerformanceCounter();
    fusion_open();
}

/* The readings of the gyroscope (rad/s), made over the last seconds, into the
 * pose and the offset.  a_data: the accelerometer's last reading (zeros before
 * the first one), NULL with no accelerometer. */
static void gyro_feed(const float (*g_list)[3], int g_count, double seconds, const float *a_data)
{
    const int has_accel = a_data != NULL;

    /* the fastest reading of the batch: the trust in the gravity */
    double g_mag = 0.0;
    for (int k = 0; k < g_count; k++)
    {
        const double m = sqrt((double)g_list[k][0] * g_list[k][0] +
                              (double)g_list[k][1] * g_list[k][1] +
                              (double)g_list[k][2] * g_list[k][2]);
        if (m > g_mag) g_mag = m;
    }
    double a_norm = 0.0;
    if (has_accel)
    {
        a_norm = sqrt((double)a_data[0] * a_data[0] +
                      (double)a_data[1] * a_data[1] +
                      (double)a_data[2] * a_data[2]);
    }

    /* The tilt of the start's pose comes from the gravity: the accelerometer
     * at rest reads the reaction of the surface, up, so the pose with the
     * screen up is the identity.  Without it the correction would turn the
     * estimate to the real tilt after the first reading, and the offset with
     * it. */
    if (!tilt_done)
    {
        if (has_accel && a_norm > 1.0 && fabs(a_norm - GRAVITY_MS2) < 1.5)
        {
            GyroVec3 world_up = { 0.0, 0.0, 1.0 };
            GyroVec3 g_measured = {
                (double)a_data[0] / a_norm,
                (double)a_data[1] / a_norm,
                (double)a_data[2] / a_norm
            };
            GyroQuat q_tilt = quat_from_to_vec(g_measured, world_up);
            SDL_AtomicLock(&gyro_lock);
            q_est = q_tilt;
            if (has_ref)
            {
                /* a calibration came before the tilt was known: the offset
                 * starts from here, or the pose's turn would move it */
                q_ref = q_tilt;
                gyro_abs_x = gyro_abs_y = 0.0;
            }
            SDL_AtomicUnlock(&gyro_lock);
            tilt_done = 1;
        }
        else if (!has_accel || (tilt_wait += seconds) > TILT_WAIT)
        {
            /* No accel device, or seconds of readings with no gravity in
             * them (a sensor that has not started): the pose as it is held.
             * A short wait here was a trap: the first samples come late, the
             * tilt was given up with them and the correction against the
             * wrong pose made the pointer jump. */
            tilt_done = 1;
        }
    }

    /* each reading over its share of the time */
    const double dt = seconds / g_count;
    GyroQuat q_pred = q_est;
    double step = 0.0; /* rad: the gyro's turn of this pump */
    for (int k = 0; k < g_count; k++)
    {
        bias_window(g_list[k], a_data, dt);
        GyroVec3 omega = {
            (double)g_list[k][0] - gyro_bias.x,
            (double)g_list[k][1] - gyro_bias.y,
            (double)g_list[k][2] - gyro_bias.z
        };
        q_pred = integrate_gyro(q_pred, omega, dt);
        step += sqrt(omega.x * omega.x + omega.y * omega.y + omega.z * omega.z) * dt;
    }
    GyroQuat q_new = q_pred;
#ifdef GYRO_DEBUG
    /* Only for a debug build (-DGYRO_DEBUG): the extra trig and the log
     * keep out of the release's hot input path. */
    double corr_deg = 0.0; /* the error against the gravity */
    double pull_deg = 0.0; /* a second: the correction's turn */
    double delta_deg = 0.0; /* the turn from the calibration pose */
#endif

    /* Gravity correction suppresses drift when device returns to a tilt pose.
     * The accelerometer at rest reads up (the reaction of the surface), so it
     * is compared with up, not with the pull of the gravity down: the wrong
     * side here made the correction turn the estimate about by 180 degrees
     * and the pointer race. */
    if (has_accel && a_norm > 1e-3 && fabs(a_norm - GRAVITY_MS2) < ACCEL_GATE)
    {
        GyroVec3 world_up = { 0.0, 0.0, 1.0 };
        GyroVec3 g_expected = rotate_vec_by_inv_quat(q_pred, world_up);
        GyroVec3 g_measured = {
            (double)a_data[0] / a_norm,
            (double)a_data[1] / a_norm,
            (double)a_data[2] / a_norm
        };
        /* r = from_to(g_measured, g_expected): r^-1 * g_expected * r =
         * g_measured, so q_pred * r turns the predicted gravity onto the
         * measured one.  The other order (as in the original example) turns
         * the estimate away from the gravity: it walked to a flip of 180
         * degrees and the pointer jumped at rest. */
        GyroQuat corr = quat_from_to_vec(g_measured, g_expected);
        double g_err = fabs(a_norm - GRAVITY_MS2);
        double factor = (1.0 - exp(-ACCEL_RATE * seconds)) * (1.0 - g_err / ACCEL_GATE);
        /* A fast turn keeps |a| near 9.81 while its centripetal/tangential
         * parts point the "gravity" the wrong way: fade the correction out
         * with the turn's speed, so quick swings are not dragged toward a
         * false gravity. */
        factor *= clampd((ACCEL_TRUST_MAX_RAD - g_mag) /
                         (ACCEL_TRUST_MAX_RAD - ACCEL_TRUST_MIN_RAD), 0.0, 1.0);
        const double error = 2.0 * acos(clampd(fabs(corr.w), -1.0, 1.0));
        factor = hide_pull(factor, error, step / seconds, seconds);
        q_new = quat_normalize(quat_mul(q_pred, quat_scale(corr, clampd(factor, 0.0, 1.0))));
#ifdef GYRO_DEBUG
        corr_deg = error * 57.29577951308232;
        pull_deg = factor * corr_deg / seconds;
#endif
    }

    SDL_AtomicLock(&gyro_lock);
    q_est = q_new; /* under the lock: Game_GyroCalibrate reads it */
    if (has_ref)
    {
        /* Relative rotation from calibration pose: q_delta = conj(q_ref) * q_est.
         * It maps the device's axes of now into the calibration pose.  The
         * pointer's angles are the deflections of the screen's own axes: the
         * angle of the screen-right axis (about it: vertical) and of the
         * screen-up axis (about it: horizontal).  Reading them off the
         * screen's axes instead of the axis-angle's x/y components keeps the
         * combined x/y/z turns from mixing: gravity fixes only the tilt, and
         * a yaw about the vertical must not leak into the other two. */
        GyroQuat q_delta = quat_normalize(quat_mul(quat_conjugate(q_ref), q_est));
        GyroVec3 d_right, d_up, u, v;
        double right_ang, up_ang;
        switch (SDL_GetDisplayOrientation(0))
        {
            case SDL_ORIENTATION_LANDSCAPE:
                d_right = (GyroVec3){ 0.0, -1.0, 0.0 };
                d_up = (GyroVec3){ 1.0, 0.0, 0.0 };
                break;
            case SDL_ORIENTATION_LANDSCAPE_FLIPPED:
                d_right = (GyroVec3){ 0.0, 1.0, 0.0 };
                d_up = (GyroVec3){ -1.0, 0.0, 0.0 };
                break;
            case SDL_ORIENTATION_PORTRAIT_FLIPPED:
                d_right = (GyroVec3){ -1.0, 0.0, 0.0 };
                d_up = (GyroVec3){ 0.0, -1.0, 0.0 };
                break;
            default:
                d_right = (GyroVec3){ 1.0, 0.0, 0.0 };
                d_up = (GyroVec3){ 0.0, 1.0, 0.0 };
                break;
        }
        u = rotate_vec_by_quat(q_delta, d_right);
        v = rotate_vec_by_quat(q_delta, d_up);
        /* atan2 of the axis' deflection: the angle of the turn about the
         * other screen axis, signed, for any size of turn (small rotations
         * reduce to the old axis-angle x/y components) */
        up_ang = atan2(vec_dot(u, vec_cross(d_up, d_right)), vec_dot(u, d_right));
        right_ang = atan2(vec_dot(v, vec_cross(d_right, d_up)), vec_dot(v, d_up));

#ifdef GYRO_DEBUG
        delta_deg = 2.0 * acos(clampd(q_delta.w, -1.0, 1.0)) * 57.29577951308232;
#endif

        const double scale = 0.3 * (double)SDL_AtomicGet(&gyro_speed);
        gyro_abs_x = -up_ang * scale;
        gyro_abs_y = -right_ang * scale * 4.0 / 3.0;
    }
    else if (tilt_done)
    {
        q_ref = q_est;
        has_ref = 1;
    }

#ifdef GYRO_DEBUG
    /* The sensor's readings and the offset, ten times a second.  rate is the
     * readings per second over the window (the sensor's frequency), pumps the
     * pump's own rate, n the readings this pump took at once. */
    {
        static Uint64 next_log, prev_log;
        static unsigned last_pumps, last_readings;
        Uint64 t = SDL_GetPerformanceCounter();
        if (t >= next_log)
        {
            const double dt = (double)(t - prev_log) / (double)SDL_GetPerformanceFrequency();
            if (dt > 0.0)
                fprintf(stderr,
                        "GYRO rate=%.0f/s pumps=%.0f/s n=%d g=%.4f %.4f %.4f |a|=%.3f bias=%.4f %.4f %.4f | "
                        "step=%.3f corr=%.3f pull=%.3f delta=%.3f abs=%.4f %.4f age=%.1f\n",
                        (double)(dbg_readings - last_readings) / dt,
                        (double)(dbg_pumps - last_pumps) / dt, g_count,
                        g_list[g_count - 1][0], g_list[g_count - 1][1], g_list[g_count - 1][2], a_norm,
                        gyro_bias.x, gyro_bias.y, gyro_bias.z,
                        step * 57.29577951308232, corr_deg, pull_deg, delta_deg, gyro_abs_x, gyro_abs_y,
                        dbg_age_n > 0 ? 1e3 * dbg_age_sum / dbg_age_n : 0.0);
            dbg_age_sum = 0.0;
            dbg_age_n = 0;
            next_log = t + SDL_GetPerformanceFrequency() / 10;
            prev_log = t;
            last_pumps = dbg_pumps;
            last_readings = dbg_readings;
        }
    }
#endif
    SDL_AtomicUnlock(&gyro_lock);
}

#if defined(__ANDROID__)
#ifdef GYRO_DEBUG
/* the clock of a sensor's times */
static double boot_seconds(void)
{
    struct timespec t;

    clock_gettime(CLOCK_BOOTTIME, &t);
    return (double)t.tv_sec + 1e-9 * (double)t.tv_nsec;
}
#endif

/* The thread of the sensors: a queue of the two, on a looper of its own */
static int gyro_reader(void *data)
{
    ASensorManager *manager = ASensorManager_getInstance();
    ALooper *looper = ALooper_prepare(ALOOPER_PREPARE_ALLOW_NON_CALLBACKS);
    const ASensor *gyro = NULL, *accel = NULL;
    ASensorEventQueue *queue = NULL;
    float a_data[3] = { 0.0f, 0.0f, 0.0f };
    int64_t last = 0;

    (void)data;
    if (manager != NULL && looper != NULL)
    {
        gyro = ASensorManager_getDefaultSensor(manager, ASENSOR_TYPE_GYROSCOPE);
        accel = ASensorManager_getDefaultSensor(manager, ASENSOR_TYPE_ACCELEROMETER);
        if (gyro != NULL) queue = ASensorManager_createEventQueue(manager, looper, 1, NULL, NULL);
    }
    if (queue == NULL || ASensorEventQueue_enableSensor(queue, gyro) < 0)
    {
        if (queue != NULL) ASensorManager_destroyEventQueue(manager, queue);
        SDL_AtomicSet(&reader_failed, 1);
        return 1;
    }
    /* a rate that is refused leaves the default one: the times still hold */
    ASensorEventQueue_setEventRate(queue, gyro, READER_PERIOD_US);
    if (accel != NULL && ASensorEventQueue_enableSensor(queue, accel) >= 0)
        ASensorEventQueue_setEventRate(queue, accel, READER_PERIOD_US);
    else
        accel = NULL;
    fprintf(stderr, "Gyro_Mouse: gyro=%s, accel=%s, read directly\n",
            ASensor_getName(gyro), accel != NULL ? ASensor_getName(accel) : "none");
    SDL_SetThreadPriority(SDL_THREAD_PRIORITY_HIGH);
    fusion_open();

    while (!SDL_AtomicGet(&reader_stop))
    {
        ASensorEvent events[16];
        ssize_t got;

        /* it wakes with no reading too, to see reader_stop */
        ALooper_pollOnce(50, NULL, NULL, NULL);
#ifdef GYRO_DEBUG
        dbg_pumps++;
#endif
        while ((got = ASensorEventQueue_getEvents(queue, events, 16)) > 0)
        {
            for (ssize_t i = 0; i < got; i++)
            {
                if (events[i].type == ASENSOR_TYPE_ACCELEROMETER)
                {
                    SDL_memcpy(a_data, events[i].data, sizeof(a_data));
                }
                else if (events[i].type == ASENSOR_TYPE_GYROSCOPE)
                {
                    const double seconds = 1e-9 * (double)(events[i].timestamp - last);
                    float reading[1][3];

                    SDL_memcpy(reading[0], events[i].data, sizeof(reading[0]));
                    last = events[i].timestamp;
#ifdef GYRO_DEBUG
                    dbg_readings++;
                    SDL_AtomicLock(&gyro_lock);
                    dbg_reading_time = 1e-9 * (double)last;
                    SDL_AtomicUnlock(&gyro_lock);
#endif
                    /* the first one, or a pause of the program (Android keeps
                     * the sensors from one in the background): no turn */
                    if (seconds <= 0.0 || seconds > 0.1) continue;
                    gyro_feed(reading, 1, seconds, accel != NULL ? a_data : NULL);
                }
            }
        }
    }

    ASensorEventQueue_disableSensor(queue, gyro);
    if (accel != NULL) ASensorEventQueue_disableSensor(queue, accel);
    ASensorManager_destroyEventQueue(manager, queue);
    fusion_close();
    return 0;
}

static void reader_close(void)
{
    if (reader_thread == NULL) return;
    SDL_AtomicSet(&reader_stop, 1);
    SDL_WaitThread(reader_thread, NULL);
    reader_thread = NULL;
}

/* Nonzero while the thread reads the sensors, or is about to; it is started here */
static int reader_open(void)
{
    if (SDL_AtomicGet(&reader_failed))
    {
        reader_close();
        return 0;
    }
    if (reader_thread != NULL) return 1;
    SDL_AtomicSet(&reader_stop, 0);
    reader_thread = SDL_CreateThread(gyro_reader, "gyroscope", NULL);
    if (reader_thread == NULL) SDL_AtomicSet(&reader_failed, 1);
    return reader_thread != NULL;
}
#endif

void Game_GyroPump(void)
{
    float a_data[3] = { 0.0f, 0.0f, 0.0f };
    double seconds;
    Uint64 now;

    if (!SDL_AtomicGet(&gyro_wanted))
    {
#if defined(__ANDROID__)
        reader_close();
#endif
        if (gyro_sensor != NULL) gyro_close();
        return;
    }
#if defined(__ANDROID__)
    if (reader_open()) return;
#endif
    if (gyro_sensor == NULL)
    {
        if (!gyro_failed) gyro_start();
        return;
    }

    now = SDL_GetPerformanceCounter();
    seconds = (double)(now - gyro_last) / (double)SDL_GetPerformanceFrequency();
    gyro_last = now;
#ifdef GYRO_DEBUG
    dbg_pumps++;
#endif

    /* Every reading of the gyro, from the queue: SDL keeps only the last
     * one in the sensor, and the pump is not always faster than the sensor.
     * SDL2 on Android gives them no time (timestamp_us 0): the time since
     * the last reading is shared out evenly among the ones that came. */
    float g_list[GYRO_READINGS][3];
    int g_count = 0;
    SDL_SensorID gyro_id = SDL_SensorGetInstanceID(gyro_sensor);
    SDL_Event events[16];
    int got;

    SDL_SensorUpdate();
    while ((got = SDL_PeepEvents(events, 16, SDL_GETEVENT, SDL_SENSORUPDATE, SDL_SENSORUPDATE)) > 0)
    {
        for (int e = 0; e < got; e++)
        {
            if (events[e].sensor.which != gyro_id) continue;
            if (g_count == GYRO_READINGS)
            {
                /* more than the pump's share: the oldest go */
                SDL_memmove(g_list[0], g_list[1], sizeof(g_list[0]) * (GYRO_READINGS - 1));
                g_count--;
            }
            SDL_memcpy(g_list[g_count++], events[e].sensor.data, sizeof(g_list[0]));
        }
    }
#ifdef GYRO_DEBUG
    dbg_readings += g_count;
#endif

    /* a pause of the program (Android parks the pump) is no turn: what
     * came during it goes */
    if (seconds <= 0.0 || seconds > 0.1)
    {
        gyro_pending = 0.0;
        return;
    }
    gyro_pending += seconds;
    if (g_count == 0)
    {
        if (gyro_pending > 0.1) gyro_pending = 0.0;
        return;
    }
    seconds = gyro_pending;
    gyro_pending = 0.0;

    if (accel_sensor != NULL) SDL_SensorGetData(accel_sensor, a_data, 3);
    gyro_feed(g_list, g_count, seconds, accel_sensor != NULL ? a_data : NULL);
}

void Game_GyroQuit(void)
{
#if defined(__ANDROID__)
    reader_close();
#endif
    if (gyro_sensor != NULL) gyro_close();
}

int Game_GyroMod(void)
{
    return SDL_AtomicGet(&gyro_wanted);
}

int Game_GyroOn(void)
{
    return SDL_AtomicGet(&gyro_wanted) && SDL_AtomicGet(&gyro_open);
}

/* Returns absolute offset from calibration pose (does not clear accumulator) */
void Game_GyroTake(double *dx, double *dy)
{
    SDL_AtomicLock(&gyro_lock);
    *dx = gyro_abs_x;
    *dy = gyro_abs_y;
#if defined(GYRO_DEBUG) && defined(__ANDROID__)
    if (dbg_reading_time > 0.0)
    {
        dbg_age_sum += boot_seconds() - dbg_reading_time;
        dbg_age_n++;
    }
#endif
    SDL_AtomicUnlock(&gyro_lock);
#if defined(GAME_GYRO_INVERT)
    /* a game that turns by the pointer's way from the centre may turn the
     * other way than the device: 1 inverts across, 2 up and down */
    if (GAME_GYRO_INVERT & 1) *dx = -*dx;
    if (GAME_GYRO_INVERT & 2) *dy = -*dy;
#endif
}

/* the panel's items: the mod, and its speed */
static void gyro_item_press(void)
{
    SDL_AtomicSet(&gyro_wanted, !SDL_AtomicGet(&gyro_wanted));
    TouchGamepad_Relayout();
}

static const char *gyro_item_state(void)
{
    return SDL_AtomicGet(&gyro_wanted) ? "on" : "off";
}

static const Game_OsdItem gyro_item = {
    "Gyroscope as mouse", NULL, gyro_item_press, gyro_item_state, "Gyro_Mouse", NULL, NULL, NULL, NULL
};

static const char *const speed_names[] = { "1", "2", "3", "4", "5", "6", "7", "8", "9" };

static int speed_item_active(void)
{
    return SDL_AtomicGet(&gyro_wanted);
}

static void speed_item_choose(int index)
{
    if (index >= 0 && index < 9) SDL_AtomicSet(&gyro_speed, index + 1);
}

static void speed_item_press(void)
{
    speed_item_choose(SDL_AtomicGet(&gyro_speed) % 9);
}

static void speed_item_step(int dir)
{
    speed_item_choose(SDL_AtomicGet(&gyro_speed) - 1 + dir);
}

static const char *speed_item_state(void)
{
    return speed_names[SDL_AtomicGet(&gyro_speed) - 1];
}

static int speed_item_count(void)
{
    return 9;
}

static const char *speed_item_value(int index)
{
    return speed_names[index];
}

static const Game_OsdItem speed_item = {
    "Gyroscope speed", speed_item_active, speed_item_press, speed_item_state, "Gyro_Mouse_Speed", speed_item_step,
    speed_item_count, speed_item_value, speed_item_choose
};

void Game_GyroAddItems(void)
{
    Game_OsdAddItem(&gyro_item);
    Game_OsdAddItem(&speed_item);
}
