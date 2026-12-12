/*
 * rcsolver — uniform distributed RC line phase-scan solver.
 *
 * Physical model (all quantities in SI-normalised units):
 *   - Uniform RC line of length L = 1 and voltage diffusion coefficient D = 1.
 *   - PDE:  u_t = u_xx on x in [0,1], u(x,0) = 0.
 *   - Near end x = 0 is driven by the bit waveform: u(0,t) = b_j (0/1 V)
 *     held for T seconds during bit j (T is 0.5 or 0.6).
 *   - Far end x = 1 is open circuited: u_x(1,t) = 0.
 *   - Gear k in 1..64 samples the far-end voltage at t = (j-1)T + k*T/64
 *     inside every bit j.
 *   - Decision for bit j is 1 iff the sampled voltage reaches the adaptive
 *     threshold theta_j: 0.35 V when the previous verdict was 0 (also for the
 *     first bit), 0.65 V when the previous verdict was 1.
 *
 * The far-end unit step response is
 *   g(t) = 1 - (4/pi) * sum_{n>=0} (-1)^n/(2n+1)
 *                 * exp(-(2n+1)^2 * pi^2 * t / 4)
 * (eigenfunctions sin((n+1/2)*pi*x), Neumann at x=1, Dirichlet at x=0).
 * For a fixed gear offset delta = k*T/64 the sample of bit j is the causal
 * convex convolution
 *   v_j = sum_{r=0}^{min(M,j-1)} b_{j-r} * w_r,
 *   w_0 = g(delta),
 *   w_r = g(r*T + delta) - g((r-1)*T + delta), r >= 1.
 * The weights telescope to 1 and decay like exp(-pi^2*T*r/4); the default
 * M = 48 truncation leaves a tail below 1e-25 for T >= 0.5.
 *
 * The cascade metric ("flip one verdict, count the longest run of wrong
 * decisions from that bit, to the end of the string") is reduced to one
 * forward pass: define p_j = 1 when bit j would be wrong if the preceding
 * verdict were the flipped (opposite) bit.  While the perturbed chain stays
 * wrong its state is uniquely d_{j-1} = 1 - b_{j-1}, so p_j is a fixed
 * per-position value; the best flip run is 1 + longest consecutive run of
 * p_j = 1, and the earliest start is the start index of the earliest such
 * longest run (1 when every p_j = 0).
 *
 * This header is the stable C ABI used by the CLI, the HTTP service and any
 * external bench that links librcsolver.
 */
#ifndef RCSOLVER_RCSOLVER_H
#define RCSOLVER_RCSOLVER_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RC_VERSION_MAJOR 1
#define RC_VERSION_MINOR 0
#define RC_VERSION_PATCH 0
#define RC_VERSION_STRING "1.0.0"

#define RC_PHASE_COUNT 64
#define RC_MAX_BITS 65536
#define RC_T_A 0.5
#define RC_T_B 0.6
#define RC_TH_LOW 0.35
#define RC_TH_HIGH 0.65

/* Return codes. */
enum rc_status {
    RC_OK = 0,
    RC_ERR_ARG = 1,    /* null pointer / bad size */
    RC_ERR_BITS = 2,   /* empty, too long, or contains chars other than 0/1 */
    RC_ERR_T = 3,      /* T is not 0.5 or 0.6 */
    RC_ERR_K = 4       /* gear k outside 1..64 */
};

/* One gear (phase) result. */
typedef struct rc_phase_result {
    int    k;                 /* gear index, 1..64 */
    double T;                 /* bit width used */
    double sample_offset;     /* k*T/64, seconds after the bit starts */
    double last_voltage;      /* far-end sampled voltage of the LAST bit, V */
    int    first_error;       /* 1-based position of first wrong decision; 0 = all correct */
    int    correct;           /* 1 iff all N decisions equal the transmitted bits */
    int    cascade_length;    /* max consecutive errors after one forced verdict flip;
                                 meaningful only when correct != 0; >= 1 */
    int    cascade_start;     /* 1-based earliest start attaining cascade_length */
} rc_phase_result_t;

/* Anchor check row (the three published validation cases). */
typedef struct rc_anchor_check {
    const char *name;         /* static storage, do not free */
    int         ok;           /* 1 if the anchor holds */
    double      observed;     /* measured value (voltage or run length) */
    double      expected;     /* published reference value */
    double      tolerance;    /* absolute tolerance used */
} rc_anchor_check_t;

/*
 * Scan all 64 gears for a bit string.
 *   bits : pointer to NUL-terminated or exactly `len`-long 0/1 string.
 *   len  : length in bytes (may be 0 together with a NUL-terminated string;
 *          in that case strlen is used).
 *   T    : 0.5 or 0.6 (other values -> RC_ERR_T).
 *   out  : caller array of at least RC_PHASE_COUNT rc_phase_result_t.
 * Returns RC_OK on success, otherwise an rc_status code and no output written.
 */
int rc_scan_all(const char *bits, size_t len, double T,
                rc_phase_result_t *out);

/* Scan a single gear k in [1, RC_PHASE_COUNT]. */
int rc_scan_phase(const char *bits, size_t len, double T, int k,
                  rc_phase_result_t *out);

/* Run the three published anchors.  Fills up to `max_checks` rows and returns
 * the number of rows written (always 5) or -1 on API misuse. */
int rc_run_anchors(rc_anchor_check_t *checks, int max_checks);

/* Human-readable one-line version string. */
const char *rc_version(void);

/* Peak resident set size of the current process in KiB (Linux; 0 elsewhere).
 * Wraps getrusage(RUSAGE_SELF). */
long rc_peak_rss_kb(void);

/* Authoritative high-water-mark RSS in KiB read from /proc/self/status
 * (VmHWM).  Equivalent to rc_peak_rss_kb on a normal kernel, but robust against
 * sandboxed getrusage accounting quirks.  Returns 0 when unavailable. */
long rc_proc_vmhwm_kb(void);

#ifdef __cplusplus
}
#endif

#endif /* RCSOLVER_RCSOLVER_H */
