/*
 * link_example.c — minimal bench that links librcsolver and reproduces the
 * published anchors.
 *
 * Build against the installed library:
 *   gcc -O2 -std=c11 -I/usr/local/include examples/link_example.c \
 *       -L/usr/local/lib -lrcsolver -lm -lpthread -o /tmp/link_example
 * or against the build tree:
 *   gcc -O2 -std=c11 -Iinclude examples/link_example.c \
 *      build/librcsolver.a -lm -lpthread -o /tmp/link_example
 * (Use g++ instead if compiling the example as C++.)
 */
#include "rcsolver/rcsolver.h"

#include <math.h>
#include <stdio.h>

static int check(const char *name, int ok, double observed, double expected, double tol) {
    int good = ok && fabs(observed - expected) <= tol;
    printf("[%s] %-48s observed=%.10g expected=%.10g\n",
           good ? "PASS" : "FAIL", name, observed, expected);
    return good;
}

int main(void) {
    rc_phase_result_t p32, p40, p56;
    if (rc_scan_phase("101011", 6, 0.5, 32, &p32) != RC_OK) return 1;
    if (rc_scan_phase("101011", 6, 0.5, 40, &p40) != RC_OK) return 1;
    if (rc_scan_phase("101011", 6, 0.5, 56, &p56) != RC_OK) return 1;

    int rc = 0;
    rc |= !check("k=32 first error position == 1", p32.first_error == 1,
                 (double)p32.first_error, 1.0, 0.0);
    rc |= !check("k=40 last voltage ~ 0.86690456", p40.last_voltage > 0,
                 p40.last_voltage, 0.86690456, 1e-6);
    rc |= !check("k=40 cascade length == 5", p40.cascade_length == 5,
                 (double)p40.cascade_length, 5.0, 0.0);
    rc |= !check("k=40 cascade start == 1", p40.cascade_start == 1,
                 (double)p40.cascade_start, 1.0, 0.0);
    rc |= !check("k=56 cascade length == 1", p56.cascade_length == 1,
                 (double)p56.cascade_length, 1.0, 0.0);

    /* Full sweep of a 65536-bit string: the release solver must stay small. */
    static char big[RC_MAX_BITS];
    for (int i = 0; i < RC_MAX_BITS; ++i) big[i] = (i & 1) ? '0' : '1';
    rc_phase_result_t all[RC_PHASE_COUNT];
    if (rc_scan_all(big, RC_MAX_BITS, 0.5, all) != RC_OK) return 1;
    printf("full sweep ok: k=40 last=%.12f peak_rss_kb=%ld\n",
           all[39].last_voltage, rc_peak_rss_kb());
    return rc;
}
