/*
 * rcserve — minimal dependency-free HTTP/1.1 front-end for librcsolver.
 *
 * Builds with the same Makefile as rcscan and links librcsolver statically;
 * the release process is a tiny native binary (peak RSS well under 16 MiB).
 *
 * Routes (all return JSON):
 *   GET  /                      service / API description
 *   GET  /healthz               liveness + peak RSS
 *   GET  /selftest              the three published anchors over HTTP
 *   GET  /scan?bits=101011&T=0.5[&k=40]
 *   POST /scan                  {"bits":"101011","T":0.5[,"k":40]}
 *   GET  /phase?bits=...&T=...&k=40
 *   POST /phase                 {"bits":...,"T":...,"k":40}
 *   POST /batch                 {"requests":[{...},{...}]}
 * Prefix aliases /api, /api/v1, /v1, /rc and endpoint aliases
 * scan|sweep|solve are accepted.  POST / is treated as /scan.
 */
#include "rcsolver/rcsolver.h"
#include "minijson.h"
#include "rcapi.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

namespace {

std::atomic<int> g_requests{0};

bool sendAll(int fd, const std::string &data) {
    size_t off = 0;
    while (off < data.size()) {
        ssize_t n = ::send(fd, data.data() + off, data.size() - off, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        off += static_cast<size_t>(n);
    }
    return true;
}

std::string httpResponse(int status, const std::string &body,
                         const char *contentType = "application/json; charset=utf-8") {
    const char *reason = "OK";
    switch (status) {
        case 200: reason = "OK"; break;
        case 204: reason = "No Content"; break;
        case 400: reason = "Bad Request"; break;
        case 404: reason = "Not Found"; break;
        case 405: reason = "Method Not Allowed"; break;
        case 413: reason = "Payload Too Large"; break;
        case 500: reason = "Internal Server Error"; break;
    }
    std::string h;
    h += "HTTP/1.1 " + std::to_string(status) + " " + reason + "\r\n";
    h += "Content-Type: " + std::string(contentType) + "\r\n";
    h += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    h += "Connection: close\r\n";
    h += "Access-Control-Allow-Origin: *\r\n";
    h += "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n";
    h += "Access-Control-Allow-Headers: Content-Type, Authorization\r\n";
    h += "Cache-Control: no-store\r\n";
    h += "X-RC-Solver: " + std::string(rc_version()) + "\r\n";
    h += "\r\n";
    h += body;
    return h;
}

std::string serviceInfo() {
    std::string j = "{";
    j += "\"ok\":true,";
    j += "\"service\":\"rc-phase-scan\",";
    j += "\"version\":\"" + std::string(rc_version()) + "\",";
    j += "\"model\":\"uniform RC line L=1 D=1, u_t=u_xx, u(0,t)=bits, u_x(1,t)=0\",";
    j += "\"phases\":64,";
    j += "\"bits_max\":" + std::to_string(RC_MAX_BITS) + ",";
    j += "\"T_allowed\":[0.5,0.6],";
    j += "\"thresholds\":{\"low\":0.35,\"high\":0.65,\"first\":0.35},";
    j += "\"endpoints\":{";
    j += "\"health\":\"GET /healthz\",";
    j += "\"selftest\":\"GET /selftest\",";
    j += "\"scan_all\":\"POST /scan {\\\"bits\\\":\\\"101011\\\",\\\"T\\\":0.5}\",";
    j += "\"scan_one\":\"POST /phase {\\\"bits\\\":\\\"101011\\\",\\\"T\\\":0.5,\\\"k\\\":40}\",";
    j += "\"batch\":\"POST /batch {\\\"requests\\\":[...]}\",";
    j += "\"get_scan\":\"GET /scan?bits=101011&T=0.5\"";
    j += "},";
    j += "\"anchors\":{";
    j += "\"k32_first_error\":1,";
    j += "\"k40_last_voltage\":0.86690456,";
    j += "\"k40_cascade\":{\"length\":5,\"start\":1},";
    j += "\"k56_cascade\":{\"length\":1,\"start\":1}";
    j += "},";
    j += "\"peak_rss_kb\":" + std::to_string(rc_peak_rss_kb());
    j += "}";
    return j;
}

std::string healthJson() {
    return "{\"ok\":true,\"status\":\"ok\",\"service\":\"rc-phase-scan\","
           "\"version\":\"" + std::string(rc_version()) + "\","
           "\"requests_served\":" + std::to_string(g_requests.load()) + ","
           "\"peak_rss_kb\":" + std::to_string(rc_peak_rss_kb()) + ","
           "\"vmhwm_kb\":" + std::to_string(rc_proc_vmhwm_kb()) +
           ",\"rss_limit_kb\":16384}";
}

std::string selftestJson() {
    rc_anchor_check_t checks[8];
    int n = rc_run_anchors(checks, 8);
    bool allOk = n == 5;
    std::string j = "{\"ok\":" + std::string(allOk ? "true" : "false") + ",\"checks\":[";
    for (int i = 0; i < n; ++i) {
        if (i) j += ",";
        j += "{";
        j += "\"name\":" + minijson::qstr(checks[i].name) + ",";
        j += "\"ok\":" + std::string(checks[i].ok ? "true" : "false") + ",";
        j += "\"observed\":" + minijson::num(checks[i].observed) + ",";
        j += "\"expected\":" + minijson::num(checks[i].expected) + ",";
        j += "\"tolerance\":" + minijson::num(checks[i].tolerance);
        j += "}";
        if (!checks[i].ok) allOk = false;
    }
    j += "],\"peak_rss_kb\":" + std::to_string(rc_peak_rss_kb()) +
         ",\"vmhwm_kb\":" + std::to_string(rc_proc_vmhwm_kb()) + "}";
    return j;
}

/* Core scan for one validated request; returns HTTP status and JSON body. */
std::pair<int, std::string> runRequest(const rcapi::Request &req) {
    if (req.bits.empty()) {
        return {400, rcapi::errorJson(400, "empty_bits", "bits must be a non-empty 0/1 string")};
    }
    if (req.bits.size() > static_cast<size_t>(RC_MAX_BITS)) {
        return {400, rcapi::errorJson(400, "bits_too_long",
                                      "bits length exceeds " + std::to_string(RC_MAX_BITS))};
    }
    for (char c : req.bits) {
        if (c != '0' && c != '1') {
            return {400, rcapi::errorJson(400, "invalid_bits",
                                         "bits may contain only '0' and '1'")};
        }
    }
    if (std::fabs(req.T - RC_T_A) > 1e-9 && std::fabs(req.T - RC_T_B) > 1e-9) {
        return {400, rcapi::errorJson(400, "invalid_T", "T must be 0.5 or 0.6")};
    }

    if (req.hasK) {
        if (req.k < 1 || req.k > RC_PHASE_COUNT) {
            return {400, rcapi::errorJson(400, "invalid_k",
                                         "k must be in 1..64")};
        }
        rc_phase_result_t p;
        int st = rc_scan_phase(req.bits.c_str(), req.bits.size(), req.T, req.k, &p);
        if (st != RC_OK) {
            return {400, rcapi::errorJson(400, "solver_error", "rc_scan_phase status " +
                                                                 std::to_string(st))};
        }
        return {200, rcapi::scanEnvelope(req, &p, 1, p.k)};
    }

    std::vector<rc_phase_result_t> phases(RC_PHASE_COUNT);
    int st = rc_scan_all(req.bits.c_str(), req.bits.size(), req.T, phases.data());
    if (st != RC_OK) {
        return {400, rcapi::errorJson(400, "solver_error",
                                     "rc_scan_all status " + std::to_string(st))};
    }
    return {200, rcapi::scanEnvelope(req, phases.data(), RC_PHASE_COUNT, 0)};
}

/* Strip routing prefixes and classify the endpoint. */
enum class Route { Root, Health, SelfTest, Scan, Phase, Batch, NotFound };

Route classify(const std::string &pathIn) {
    std::string p = pathIn;
    /* strip query already removed by caller */
    while (!p.empty() && p.front() == '/') p.erase(p.begin());
    /* remove trailing slash */
    while (p.size() > 1 && p.back() == '/') p.pop_back();

    /* strip known prefixes */
    static const char *prefixes[] = {"api/v1/", "api/", "v1/", "rc/"};
    bool stripped = true;
    while (stripped) {
        stripped = false;
        for (const char *pre : prefixes) {
            size_t n = std::strlen(pre);
            if (p.compare(0, n, pre) == 0) {
                p.erase(0, n);
                stripped = true;
                break;
            }
        }
    }
    if (p.empty() || p == "index" || p == "index.html") return Route::Root;
    if (p == "health" || p == "healthz" || p == "ping" || p == "ready") return Route::Health;
    if (p == "selftest" || p == "anchors" || p == "anchor") return Route::SelfTest;
    if (p == "scan" || p == "sweep" || p == "solve" || p == "scans" ||
        p == "scan-phase" || p == "scan_phase" || p == "scanphase" ||
        p == "phase-sweep" || p == "phase_sweep" || p == "phases" ||
        p == "rc-scan" || p == "rcscan" || p == "rc")
        return Route::Scan;
    if (p == "phase" || p == "phase-scan" || p == "phase_scan" || p == "gear" ||
        p == "one-phase")
        return Route::Phase;
    if (p == "batch" || p == "bulk" || p == "batch-scan") return Route::Batch;
    return Route::NotFound;
}

void handleConnection(int fd) {
    struct timeval tv;
    tv.tv_sec = 15;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    std::string raw;
    char buf[8192];
    size_t headerEnd = std::string::npos;
    while (headerEnd == std::string::npos && raw.size() < 1u << 20) {
        ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            ::close(fd);
            return;
        }
        raw.append(buf, static_cast<size_t>(n));
        headerEnd = raw.find("\r\n\r\n");
    }
    if (headerEnd == std::string::npos) {
        std::string b = rcapi::errorJson(400, "bad_request", "malformed or oversized request");
        sendAll(fd, httpResponse(400, b));
        ::close(fd);
        return;
    }

    std::string headerBlock = raw.substr(0, headerEnd);
    std::string body = raw.substr(headerEnd + 4);

    /* Request line: METHOD SP target SP HTTP/x */
    size_t eol = headerBlock.find("\r\n");
    std::string requestLine = headerBlock.substr(0, eol);
    std::string method, target;
    {
        size_t sp1 = requestLine.find(' ');
        if (sp1 == std::string::npos) {
            sendAll(fd, httpResponse(400, rcapi::errorJson(400, "bad_request", "bad request line")));
            ::close(fd);
            return;
        }
        method = requestLine.substr(0, sp1);
        size_t sp2 = requestLine.find(' ', sp1 + 1);
        target = requestLine.substr(sp1 + 1, sp2 == std::string::npos ? std::string::npos
                                                                       : sp2 - sp1 - 1);
    }

    /* Content-Length */
    size_t contentLength = 0;
    {
        std::string lowerHeaders = headerBlock;
        for (char &c : lowerHeaders) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        size_t cl = lowerHeaders.find("content-length:");
        if (cl != std::string::npos) {
            contentLength = static_cast<size_t>(std::strtoul(
                headerBlock.c_str() + cl + std::strlen("content-length:"), nullptr, 10));
        }
    }
    /* A legal request body is at most ~64 KiB of bits plus JSON framing; cap
     * well above that to protect the tiny release process. */
    constexpr size_t MAX_BODY = 1u << 20;
    if (contentLength > MAX_BODY) {
        std::string b = rcapi::errorJson(413, "payload_too_large",
                                         "request body exceeds 1 MiB");
        sendAll(fd, httpResponse(413, b));
        ::close(fd);
        return;
    }
    while (body.size() < contentLength) {
        ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        body.append(buf, static_cast<size_t>(n));
    }
    if (body.size() > contentLength) body.resize(contentLength);

    size_t qpos = target.find('?');
    std::string path = qpos == std::string::npos ? target : target.substr(0, qpos);
    std::string query = qpos == std::string::npos ? std::string() : target.substr(qpos + 1);
    auto qmap = rcapi::parseQuery(query);
    Route route = classify(path);

    g_requests.fetch_add(1);
    std::string respBody;
    int status = 200;

    if (method == "OPTIONS") {
        sendAll(fd, httpResponse(204, ""));
        ::close(fd);
        return;
    }

    try {
        if (route == Route::Root && method == "GET") {
            respBody = serviceInfo();
        } else if (route == Route::Health) {
            respBody = healthJson();
        } else if (route == Route::SelfTest) {
            respBody = selftestJson();
        } else if (route == Route::Scan || route == Route::Phase ||
                   (route == Route::Root && method == "POST")) {
            rcapi::Request req;
            std::string err;
            std::string errCode = "bad_request";
            bool ok = false;
            if (method == "GET") {
                ok = rcapi::extractFromQuery(qmap, &req, &err);
                if (route == Route::Phase && !req.hasK) {
                    err = "/phase requires k in 1..64";
                    ok = false;
                }
            } else if (method == "POST") {
                minijson::Value jv;
                if (!minijson::parse(body, &jv)) {
                    errCode = "invalid_json";
                    err = "request body is not valid JSON";
                } else {
                    ok = rcapi::extractFromJson(jv, &req, &err);
                    if (route == Route::Phase && !req.hasK) {
                        err = "/phase requires \"k\" in 1..64";
                        ok = false;
                    }
                }
            } else {
                status = 405;
                respBody = rcapi::errorJson(405, "method_not_allowed", "use GET or POST");
            }
            if (status != 405) {
                if (!ok) {
                    status = 400;
                    respBody = rcapi::errorJson(400, errCode, err);
                } else {
                    auto [st, rb] = runRequest(req);
                    status = st;
                    respBody = rb;
                }
            }
        } else if (route == Route::Batch && method == "POST") {
            minijson::Value jv;
            if (!minijson::parse(body, &jv) || !jv.isObject()) {
                status = 400;
                respBody = rcapi::errorJson(400, "invalid_json", "batch body must be a JSON object");
            } else {
                const minijson::Value *rv = rcapi::findAny(jv, {"requests", "items", "queries"});
                if (rv == nullptr || !rv->isArray()) {
                    status = 400;
                    respBody = rcapi::errorJson(400, "bad_request",
                                                "batch requires a \"requests\" array");
                } else {
                    std::string out = "{\"ok\":true,\"results\":[";
                    int idx = 0;
                    for (const auto &item : rv->arr) {
                        rcapi::Request req;
                        std::string err;
                        if (!rcapi::extractFromJson(item, &req, &err)) {
                            out += (idx ? "," : "");
                            out += "{\"index\":" + std::to_string(idx) +
                                   ",\"ok\":false,\"error\":" +
                                   minijson::qstr(err) + "}";
                        } else {
                            auto [st, rb] = runRequest(req);
                            if (st != 200) {
                                out += (idx ? "," : "");
                                out += "{\"index\":" + std::to_string(idx) +
                                       ",\"http_status\":" + std::to_string(st) +
                                       ",\"result\":" + rb + "}";
                            } else {
                                out += (idx ? "," : "");
                                out += "{\"index\":" + std::to_string(idx) +
                                       ",\"result\":" + rb + "}";
                            }
                        }
                        ++idx;
                    }
                    out += "]}";
                    respBody = out;
                }
            }
        } else if (route == Route::NotFound) {
            status = 404;
            respBody = rcapi::errorJson(404, "not_found",
                                        "unknown route; see GET / for the API");
        } else {
            status = 405;
            respBody = rcapi::errorJson(405, "method_not_allowed",
                                        "route does not accept " + method);
        }
    } catch (const std::exception &e) {
        status = 500;
        respBody = rcapi::errorJson(500, "internal", e.what());
    } catch (...) {
        status = 500;
        respBody = rcapi::errorJson(500, "internal", "unknown error");
    }

    std::cerr << "[" << method << " " << path << (query.empty() ? "" : "?" + query)
              << "] -> " << status << " (" << respBody.size() << " bytes)\n";
    sendAll(fd, httpResponse(status, respBody));
    ::close(fd);
}

}  // namespace

int main(int argc, char **argv) {
    const char *host = "0.0.0.0";
    int port = 8080;
    if (const char *envPort = std::getenv("RC_PORT")) port = std::atoi(envPort);
    if (const char *envPort = std::getenv("PORT")) port = std::atoi(envPort);
    for (int i = 1; i < argc; ++i) {
        if ((std::strcmp(argv[i], "--port") == 0 || std::strcmp(argv[i], "-p") == 0) &&
            i + 1 < argc) {
            port = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--host") == 0 && i + 1 < argc) {
            host = argv[++i];
        } else if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            std::printf("rcserve %s — RC phase-scan HTTP service\n"
                        "usage: rcserve [--host 0.0.0.0] [--port 8080]\n"
                        "env: RC_PORT (or PORT)\n",
                        rc_version());
            return 0;
        }
    }
    if (port <= 0 || port > 65535) {
        std::fprintf(stderr, "invalid port %d\n", port);
        return 2;
    }

    std::signal(SIGPIPE, SIG_IGN);

    int lfd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) {
        std::perror("socket");
        return 1;
    }
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    if (std::strcmp(host, "0.0.0.0") == 0 || std::strcmp(host, "*") == 0) {
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    } else {
        if (::inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
            std::fprintf(stderr, "invalid host %s\n", host);
            return 2;
        }
    }
    if (::bind(lfd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) < 0) {
        std::perror("bind");
        return 1;
    }
    if (::listen(lfd, 128) < 0) {
        std::perror("listen");
        return 1;
    }

    std::cerr << "rcserve " << rc_version() << " listening on http://" << host << ":" << port
              << " (peak RSS tracked via /healthz)\n";

    while (true) {
        struct sockaddr_in caddr{};
        socklen_t clen = sizeof(caddr);
        int cfd = ::accept(lfd, reinterpret_cast<struct sockaddr *>(&caddr), &clen);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            std::perror("accept");
            continue;
        }
        std::thread(handleConnection, cfd).detach();
    }
    /* unreachable */
    ::close(lfd);
    return 0;
}
