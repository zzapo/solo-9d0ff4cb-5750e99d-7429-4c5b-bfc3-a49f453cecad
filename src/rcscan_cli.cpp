/*
 * rcscan — command line front-end for librcsolver.
 *
 * Usage:
 *   rcscan scan <bits> <T> [--k K] [--pretty]
 *       Sweep all 64 gears (or a single gear K) and print JSON.
 *   rcscan selftest
 *       Verify the three published anchors and report peak RSS.
 *   rcscan stress [--n N]
 *       Worst-case 64-gear sweep on an N-bit deterministic string and
 *       enforce the release-process peak RSS limit of 16 MiB.
 *   rcscan version
 *       Print the library version.
 */
#include "rcsolver/rcsolver.h"
#include "rcapi.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

void printPretty(const std::string &j) {
    int indent = 0;
    bool inStr = false;
    for (size_t i = 0; i < j.size(); ++i) {
        char c = j[i];
        if (inStr) {
            std::fputc(c, stdout);
            if (c == '\\' && i + 1 < j.size()) {
                std::fputc(j[++i], stdout);
            } else if (c == '"') {
                inStr = false;
            }
            continue;
        }
        if (c == '"') { inStr = true; std::fputc(c, stdout); continue; }
        if (c == '{' || c == '[') {
            std::fputc(c, stdout);
            std::fputc('\n', stdout);
            ++indent;
            for (int k = 0; k < indent * 2; ++k) std::fputc(' ', stdout);
        } else if (c == '}' || c == ']') {
            std::fputc('\n', stdout);
            --indent;
            for (int k = 0; k < indent * 2; ++k) std::fputc(' ', stdout);
            std::fputc(c, stdout);
        } else if (c == ',') {
            std::fputc(c, stdout);
            std::fputc('\n', stdout);
            for (int k = 0; k < indent * 2; ++k) std::fputc(' ', stdout);
        } else if (c == ':') {
            std::fputs(": ", stdout);
        } else {
            std::fputc(c, stdout);
        }
    }
    std::fputc('\n', stdout);
}

int cmdScan(int argc, char **argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: rcscan scan <bits> <T> [--k K] [--pretty]\n");
        return 2;
    }
    rcapi::Request req;
    req.bits = argv[1];
    char *end = nullptr;
    req.T = std::strtod(argv[2], &end);
    if (end == argv[2]) {
        std::fprintf(stderr, "invalid T: %s\n", argv[2]);
        return 2;
    }
    bool pretty = false;
    for (int i = 3; i < argc; ++i) {
        if (std::strcmp(argv[i], "--k") == 0 && i + 1 < argc) {
            req.k = std::atoi(argv[++i]);
            req.hasK = true;
        } else if (std::strcmp(argv[i], "--pretty") == 0) {
            pretty = true;
        } else {
            std::fprintf(stderr, "unknown argument: %s\n", argv[i]);
            return 2;
        }
    }

    if (req.hasK) {
        rc_phase_result_t p;
        int st = rc_scan_phase(req.bits.c_str(), req.bits.size(), req.T, req.k, &p);
        if (st != RC_OK) {
            std::fprintf(stderr, "rc_scan_phase failed: %d\n", st);
            return 1;
        }
        rc_phase_result_t one = p;
        std::string j = rcapi::scanEnvelope(req, &one, 1, p.k);
        if (pretty) printPretty(j); else std::fputs(j.c_str(), stdout);
        std::fputc('\n', stdout);
    } else {
        std::vector<rc_phase_result_t> phases(RC_PHASE_COUNT);
        int st = rc_scan_all(req.bits.c_str(), req.bits.size(), req.T, phases.data());
        if (st != RC_OK) {
            std::fprintf(stderr, "rc_scan_all failed: %d\n", st);
            return 1;
        }
        std::string j = rcapi::scanEnvelope(req, phases.data(), RC_PHASE_COUNT, 0);
        if (pretty) printPretty(j); else std::fputs(j.c_str(), stdout);
        std::fputc('\n', stdout);
    }
    return 0;
}

int cmdSelfTest() {
    rc_anchor_check_t checks[8];
    int n = rc_run_anchors(checks, 8);
    if (n < 0) {
        std::fprintf(stderr, "rc_run_anchors misuse\n");
        return 2;
    }
    int failures = 0;
    for (int i = 0; i < n; ++i) {
        std::printf("[%s] %s  observed=%.10g expected=%.10g tol=%.3g\n",
                     checks[i].ok ? "PASS" : "FAIL", checks[i].name,
                     checks[i].observed, checks[i].expected, checks[i].tolerance);
        if (!checks[i].ok) ++failures;
    }
    long rss = rc_peak_rss_kb();
    long hwm = rc_proc_vmhwm_kb();
    std::printf("version=%s peak_rss_kb=%ld vmhwm_kb=%ld limit_kb=16384 rss_ok=%s\n",
                rc_version(), rss, hwm,
                (hwm > 0 ? hwm : rss) <= 16384 ? "yes" : "no");
    if (failures) std::printf("selftest: %d check(s) failed\n", failures);
    else std::printf("selftest: all anchors passed\n");
    return failures ? 1 : 0;
}

int cmdStress(int argc, char **argv) {
    int n = RC_MAX_BITS;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--n") == 0 && i + 1 < argc) n = std::atoi(argv[++i]);
    }
    if (n < 1 || n > RC_MAX_BITS) {
        std::fprintf(stderr, "--n must be in 1..%d\n", RC_MAX_BITS);
        return 2;
    }
    /* Deterministic, high-entropy-ish bit string (LCG) plus an alternating
     * prefix so both long runs and transitions are exercised. */
    std::string bits;
    bits.reserve(static_cast<size_t>(n));
    unsigned long state = 0x12345678UL;
    for (int i = 0; i < n; ++i) {
        if (i % 2 == 0) bits.push_back('1');
        else bits.push_back('0');
        state = state * 6364136223846793005UL + 1442695040888963407UL;
        if ((state >> 33) & 1UL) bits[i] = '1';
        else bits[i] = '0';
    }
    std::vector<rc_phase_result_t> phases(RC_PHASE_COUNT);
    int st = rc_scan_all(bits.c_str(), bits.size(), RC_T_A, phases.data());
    if (st != RC_OK) {
        std::fprintf(stderr, "stress scan failed: %d\n", st);
        return 1;
    }
    long rss = rc_peak_rss_kb();
    long hwm = rc_proc_vmhwm_kb();
    const long limitKb = 16L * 1024;
    /* Prefer the /proc VmHWM reading; fall back to getrusage elsewhere. */
    long authoritative = hwm > 0 ? hwm : rss;
    bool rssOk = authoritative > 0 && authoritative <= limitKb;
    std::printf("{\"ok\":true,\"n\":%d,\"T\":0.5,\"phases\":%d,", n, RC_PHASE_COUNT);
    std::printf("\"k40_last_voltage\":%.17g,", phases[39].last_voltage);
    std::printf("\"k40_first_error\":%d,", phases[39].first_error);
    std::printf("\"peak_rss_kb\":%ld,\"vmhwm_kb\":%ld,\"rss_limit_kb\":%ld,\"rss_ok\":%s}\n",
                rss, hwm, limitKb, rssOk ? "true" : "false");
    return rssOk ? 0 : 3;
}

}  // namespace

int main(int argc, char **argv) {
    if (argc >= 2) {
        if (std::strcmp(argv[1], "scan") == 0) return cmdScan(argc - 1, argv + 1);
        if (std::strcmp(argv[1], "selftest") == 0) return cmdSelfTest();
        if (std::strcmp(argv[1], "stress") == 0) return cmdStress(argc - 1, argv + 1);
        if (std::strcmp(argv[1], "version") == 0) {
            std::printf("rcscan %s (librcsolver)\n", rc_version());
            return 0;
        }
        /* Shorthand: rcscan <bits> <T> ... */
        return cmdScan(argc, argv);
    }
    std::fprintf(stderr,
                 "rcscan %s — RC line phase-scan solver\n"
                 "usage:\n"
                 "  rcscan scan <bits> <T> [--k K] [--pretty]\n"
                 "  rcscan selftest\n"
                 "  rcscan stress [--n N]\n"
                 "  rcscan version\n",
                 rc_version());
    return 2;
}
