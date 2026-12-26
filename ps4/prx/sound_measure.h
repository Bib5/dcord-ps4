// SPDX-License-Identifier: AGPL-3.0-or-later
// For the test app only (sound.c includes it there): what is in each of the console's rings, in numbers, to the log.
// The sounds of the console's own menu are not in "restrict", which viewers get. Are they in "full" or "aux", and can
// the call be taken out of those again? Nothing of what is heard is kept, only how loud and how alike.
#pragma once

enum { M_RINGS = 3, M_PAST = 1 << 16, M_CALL = 1 << 17, M_WINDOW = RATE, M_LATE = RATE / 2, M_NEAR = 1024, M_STEP = 4, M_TAPS = 32 };
static struct { float at[M_PAST]; uint64_t n; float peak; } m_ring[M_RINGS];
static struct { float at[M_CALL]; uint64_t n; float peak; } m_call; // under call_lock

static void measure_call(const int16_t *stereo, int frames)
{
    pthread_mutex_lock(&call_lock);
    for (int i = 0; i < frames; i++) {
        const float v = (float)(stereo[2 * i] + stereo[2 * i + 1]) / 65536.0f;
        m_call.at[m_call.n++ % M_CALL] = v, m_call.peak = fmaxf(m_call.peak, fabsf(v));
    }
    pthread_mutex_unlock(&call_lock);
}
static void measure_ring(int which, const float *stereo, int frames)
{
    for (int i = 0; i < frames; i++) {
        const float v = (stereo[2 * i] + stereo[2 * i + 1]) * 0.5f;
        m_ring[which].at[m_ring[which].n++ % M_PAST] = v, m_ring[which].peak = fmaxf(m_ring[which].peak, fabsf(v));
    }
}

static double m_dot(const float *a, const float *b, int n)
{
    double sum = 0;
    for (int i = 0; i + 4 <= n;) { // short runs of floats: quick, and nothing is lost
        float s[4] = {0};
        for (int end = i + 1024 < n - n % 4 ? i + 1024 : n - n % 4; i < end; i += 4)
            for (int k = 0; k < 4; k++) s[k] += a[i + k] * b[i + k];
        sum += (double)s[0] + s[1] + s[2] + s[3];
    }
    return sum;
}
static double m_db(double part, double whole) { return part > 0 && whole > 0 ? 10 * log10(part / whole) : -99; }

typedef struct { int lag; double alike, times, left, left_filtered; } m_found;
// How much of c is in x (M_WINDOW frames). c has `range` more, before: x[i] is looked for at c[range - lag + i], lag 0..range.
// Takes it out of x. 0 when one of them is silent.
static int m_take_out(float *x, const float *c, int range, m_found *f)
{
    static float low_x[M_WINDOW / M_STEP], low_c[(M_WINDOW + M_LATE) / M_STEP];
    const double loud = m_dot(x, x, M_WINDOW);
    if (loud < 1e-8 * M_WINDOW || m_dot(c, c, M_WINDOW + range) < 1e-8 * M_WINDOW) return 0;
    for (int i = 0; i < M_WINDOW / M_STEP; i++) low_x[i] = x[4 * i] + x[4 * i + 1] + x[4 * i + 2] + x[4 * i + 3];
    for (int i = 0; i < (M_WINDOW + range) / M_STEP; i++) low_c[i] = c[4 * i] + c[4 * i + 1] + c[4 * i + 2] + c[4 * i + 3];
    double best = 0;
    int at = 0;
    for (int d = 0; d <= range / M_STEP; d++) {
        const double power = m_dot(low_c + d, low_c + d, M_WINDOW / M_STEP), k = m_dot(low_x, low_c + d, M_WINDOW / M_STEP);
        if (power > 1e-8 * M_WINDOW && k * k / power > best) best = k * k / power, at = d * M_STEP;
    }
    best = 0;
    int from = at;
    for (int d = at - 2 * M_STEP < 0 ? 0 : at - 2 * M_STEP; d <= at + 2 * M_STEP && d <= range; d++) {
        const double power = m_dot(c + d, c + d, M_WINDOW), k = m_dot(x, c + d, M_WINDOW);
        if (power > 0 && k * k / power > best) best = k * k / power, from = d, f->times = k / power;
    }
    f->lag = range - from, f->alike = sqrt(best / loud), f->left = m_db(loud - best, loud), f->left_filtered = 0;
    // The same with a short filter around that place: what a delay of half a frame or a change of tone would need.
    const int first = from - M_TAPS / 2, count = M_WINDOW - M_TAPS;
    if (first < 0 || first + M_WINDOW + M_TAPS > M_WINDOW + range) {
        for (int i = 0; i < M_WINDOW; i++) x[i] -= (float)f->times * c[from + i];
        return 1;
    }
    static double a[M_TAPS][M_TAPS], y[M_TAPS];
    for (int i = 0; i < M_TAPS; i++) {
        y[i] = m_dot(x, c + first + i, count);
        for (int k = 0; k <= i; k++) a[i][k] = m_dot(c + first + i, c + first + k, count) + (i == k ? 1e-7 * loud : 0);
    }
    for (int i = 0; i < M_TAPS; i++) // Cholesky, then the two triangles
        for (int k = 0; k <= i; k++) {
            double s = a[i][k];
            for (int m = 0; m < k; m++) s -= a[i][m] * a[k][m];
            a[i][k] = i == k ? sqrt(s > 1e-30 ? s : 1e-30) : s / a[k][k];
        }
    for (int i = 0; i < M_TAPS; i++) {
        for (int m = 0; m < i; m++) y[i] -= a[i][m] * y[m];
        y[i] /= a[i][i];
    }
    for (int i = M_TAPS - 1; i >= 0; i--) {
        for (int m = i + 1; m < M_TAPS; m++) y[i] -= a[m][i] * y[m];
        y[i] /= a[i][i];
    }
    for (int k = 0; k < M_TAPS; k++) {
        const float w = (float)y[k], *const p = c + first + k;
        for (int i = 0; i < M_WINDOW; i++) x[i] -= w * p[i];
    }
    f->left_filtered = m_db(m_dot(x, x, count), loud);
    return 1;
}

static float m_loudest(const float *x)
{
    float v = 0;
    for (int i = 0; i < M_WINDOW; i++) v = fmaxf(v, fabsf(x[i]));
    return v;
}
static float m_x[M_RINGS][M_WINDOW], m_c[M_WINDOW + M_LATE], m_near[M_WINDOW + 2 * M_NEAR]; // m_working's while it is set
static int64_t m_place;
static atomic_int m_working;
static pthread_t m_thread;
static int m_started;
static void *m_work(void *unused)
{
    static const char *const names[M_RINGS] = {"\"restrict\"", "\"full\" without \"restrict\"", "\"aux\""};
    (void)unused;
    m_found f = {0};
    // The rings are written together, so what both have should cancel out entirely.
    if (m_take_out(m_x[1], m_near, 2 * M_NEAR, &f))
        LOG("measure: \"restrict\" in \"full\": alike %.4f, %d frames off, times %.3f, %.0f dB left, %.0f with a filter; loudest left %.4f", f.alike, M_NEAR - f.lag, f.times, f.left, f.left_filtered, m_loudest(m_x[1]));
    for (int r = 0; r < M_RINGS; r++) {
        const float before = m_loudest(m_x[r]);
        if (m_take_out(m_x[r], m_c, M_LATE, &f)) // the place stays the same for as long as nothing is dropped on the way
            LOG("measure: the call in %s: alike %.4f, %d ms later (place %lld), times %.3f, %.0f dB left, %.0f with a filter; loudest %.4f, then %.4f", names[r], f.alike, f.lag * 1000 / RATE,
                (long long)m_place + f.lag, f.times, f.left, f.left_filtered, before, m_loudest(m_x[r]));
    }
    atomic_store(&m_working, 0);
    return NULL;
}
static void measure_end(void)
{
    if (m_started) pthread_join(m_thread, NULL);
    m_started = 0;
}
// Every 5 s, the last second of them. The work has a thread of its own: the rings hold 170 ms and do not wait.
static void measure(int64_t now)
{
    static int64_t from;
    if (!from) from = now;
    if (now - from < 5000 || atomic_load(&m_working)) return;
    from = now;
    measure_end();
    pthread_mutex_lock(&call_lock);
    const float peak = m_call.peak;
    const uint64_t call_n = m_call.n;
    m_call.peak = 0;
    for (int i = 0; i < M_WINDOW + M_LATE; i++) m_c[i] = call_n >= M_WINDOW + M_LATE ? m_call.at[(call_n - (M_WINDOW + M_LATE) + (uint64_t)i) % M_CALL] : 0;
    pthread_mutex_unlock(&call_lock);
    LOG("measure: loudest in 5 s: \"restrict\" %.4f, \"full\" %.4f, \"aux\" %.4f, the call %.4f", m_ring[0].peak, m_ring[1].peak, m_ring[2].peak, peak);
    for (int r = 0; r < M_RINGS; r++) {
        const uint64_t n = m_ring[r].n, back = M_WINDOW + M_NEAR; // so that the others have what comes a little later
        m_ring[r].peak = 0;
        for (int i = 0; i < M_WINDOW; i++) m_x[r][i] = n >= back ? m_ring[r].at[(n - back + (uint64_t)i) % M_PAST] : 0;
    }
    const uint64_t n = m_ring[0].n;
    for (int i = 0; i < M_WINDOW + 2 * M_NEAR; i++) m_near[i] = n >= M_WINDOW + 2 * M_NEAR ? m_ring[0].at[(n - (M_WINDOW + 2 * M_NEAR) + (uint64_t)i) % M_PAST] : 0;
    m_place = (int64_t)(m_ring[1].n - call_n) - M_NEAR;
    atomic_store(&m_working, 1);
    m_started = pthread_create(&m_thread, NULL, m_work, NULL) == 0;
    if (!m_started) atomic_store(&m_working, 0);
}
