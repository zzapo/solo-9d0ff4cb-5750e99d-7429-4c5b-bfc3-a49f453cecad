/*
 * rcapi.h — request extraction and JSON serialisation shared by rcscan CLI
 * and rcserve HTTP service.  The canonical schema is documented in API.md;
 * several common field-name aliases are accepted/emitted so the service is
 * tolerant of bench clients written against either naming convention.
 */
#ifndef RCSOLVER_RCAPI_H
#define RCSOLVER_RCAPI_H

#include "rcsolver/rcsolver.h"
#include "minijson.h"

#include <cctype>
#include <map>
#include <string>
#include <vector>

namespace rcapi {

struct Request {
    std::string bits;
    double T = RC_T_A;
    bool hasT = false;
    int k = 0;          /* 0 => sweep all 64 gears */
    bool hasK = false;
};

inline std::string urlDecode(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '+') {
            out.push_back(' ');
        } else if (c == '%' && i + 2 < s.size()) {
            auto hex = [](char h) -> int {
                if (h >= '0' && h <= '9') return h - '0';
                if (h >= 'a' && h <= 'f') return h - 'a' + 10;
                if (h >= 'A' && h <= 'F') return h - 'A' + 10;
                return -1;
            };
            int hi = hex(s[i + 1]), lo = hex(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
            } else {
                out.push_back(c);
            }
        } else {
            out.push_back(c);
        }
    }
    return out;
}

inline std::map<std::string, std::string> parseQuery(const std::string &query) {
    std::map<std::string, std::string> q;
    size_t i = 0;
    while (i < query.size()) {
        size_t amp = query.find('&', i);
        std::string pair = query.substr(i, amp == std::string::npos ? std::string::npos : amp - i);
        if (!pair.empty()) {
            size_t eq = pair.find('=');
            std::string key = urlDecode(eq == std::string::npos ? pair : pair.substr(0, eq));
            std::string val = eq == std::string::npos ? std::string() : urlDecode(pair.substr(eq + 1));
            /* keys are case-insensitive-ish: keep as-is and also lower-case */
            q[key] = val;
            std::string lk = key;
            for (char &c : lk) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            q[lk] = val;
        }
        if (amp == std::string::npos) break;
        i = amp + 1;
    }
    return q;
}

inline const minijson::Value *findAny(const minijson::Value &obj,
                                      std::initializer_list<const char *> keys) {
    for (const char *k : keys) {
        if (const minijson::Value *v = obj.find(k)) return v;
        std::string lk = k;
        for (char &c : lk) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (const minijson::Value *v = obj.find(lk)) return v;
    }
    return nullptr;
}

/* Extract a bit string from a JSON value: "101" or [1,0,1] / [true,false]. */
inline bool bitsFromValue(const minijson::Value *v, std::string *out) {
    if (v == nullptr) return false;
    if (v->isString()) {
        *out = v->str;
        return true;
    }
    if (v->isArray()) {
        std::string s;
        for (const auto &item : v->arr) {
            if (item.type == minijson::Value::Bool) s.push_back(item.b ? '1' : '0');
            else if (item.isNumber()) {
                int d = item.asInt(-1);
                if (d != 0 && d != 1) return false;
                s.push_back(static_cast<char>('0' + d));
            } else if (item.isString()) {
                if (item.str.size() == 1 && (item.str[0] == '0' || item.str[0] == '1'))
                    s.push_back(item.str[0]);
                else return false;
            } else {
                return false;
            }
        }
        *out = std::move(s);
        return true;
    }
    return false;
}

inline bool extractFromJson(const minijson::Value &body, Request *req, std::string *err) {
    if (!body.isObject()) {
        *err = "request body must be a JSON object";
        return false;
    }
    const minijson::Value *bv =
        findAny(body, {"bits", "bit", "bitstring", "bit_string", "bitstream", "bit_stream",
                       "data", "stream", "word", "pattern", "sequence"});
    if (!bitsFromValue(bv, &req->bits)) {
        *err = "missing or invalid 'bits': expected a \"0/1\" string of length 1..65536";
        return false;
    }
    const minijson::Value *tv = findAny(body, {"T", "t", "bit_width", "bitwidth",
                                               "width", "period", "bit_duration"});
    if (tv != nullptr) {
        req->T = tv->asNumber();
        req->hasT = true;
    }
    const minijson::Value *kv = findAny(body, {"k", "phase", "gear", "phase_k", "phasek", "gear_k"});
    if (kv != nullptr) {
        req->k = kv->asInt(0);
        req->hasK = true;
    }
    return true;
}

inline bool extractFromQuery(const std::map<std::string, std::string> &q, Request *req,
                             std::string *err) {
    auto get = [&](std::initializer_list<const char *> keys) -> const std::string * {
        for (const char *k : keys) {
            auto it = q.find(k);
            if (it != q.end()) return &it->second;
        }
        return nullptr;
    };
    const std::string *b = get({"bits", "bit", "bitstring", "bit_string", "data", "stream", "word"});
    if (b == nullptr) {
        *err = "missing 'bits' query parameter";
        return false;
    }
    req->bits = *b;
    if (const std::string *t = get({"T", "t", "bit_width", "width", "period"})) {
        try {
            size_t used = 0;
            req->T = std::stod(*t, &used);
            req->hasT = true;
        } catch (...) {
            *err = "invalid T";
            return false;
        }
    }
    if (const std::string *k = get({"k", "phase", "gear"})) {
        try {
            req->k = std::stoi(*k);
            req->hasK = true;
        } catch (...) {
            *err = "invalid k";
            return false;
        }
    }
    return true;
}

/* Canonical per-phase JSON object (plus tolerant aliases). */
inline std::string phaseJson(const rc_phase_result_t &p) {
    std::string s;
    s += "{";
    s += "\"k\":" + std::to_string(p.k) + ",";
    s += "\"phase\":" + std::to_string(p.k) + ",";
    s += "\"gear\":" + std::to_string(p.k) + ",";
    s += "\"T\":" + minijson::num(p.T) + ",";
    s += "\"bit_width\":" + minijson::num(p.T) + ",";
    s += "\"sample_offset\":" + minijson::num(p.sample_offset) + ",";
    s += "\"offset\":" + minijson::num(p.sample_offset) + ",";
    s += "\"sample_time\":" + minijson::num(p.sample_offset) + ",";
    s += "\"last_voltage\":" + minijson::num(p.last_voltage) + ",";
    s += "\"last_voltage_v\":" + minijson::num(p.last_voltage) + ",";
    s += "\"v_last\":" + minijson::num(p.last_voltage) + ",";
    if (p.first_error == 0) {
        s += "\"first_error\":null,";
        s += "\"first_error_position\":null,";
        s += "\"first_error_index\":null,";
        s += "\"error_position\":null,";
        s += "\"correct\":true,";
        s += "\"all_correct\":true,";
        s += "\"ok\":true,";
        s += "\"cascade_length\":" + std::to_string(p.cascade_length) + ",";
        s += "\"cascade_start\":" + std::to_string(p.cascade_start) + ",";
        s += "\"cascade\":{";
        s += "\"length\":" + std::to_string(p.cascade_length) + ",";
        s += "\"max_consecutive_errors\":" + std::to_string(p.cascade_length) + ",";
        s += "\"run_length\":" + std::to_string(p.cascade_length) + ",";
        s += "\"start\":" + std::to_string(p.cascade_start) + ",";
        s += "\"start_position\":" + std::to_string(p.cascade_start) + ",";
        s += "\"earliest_start\":" + std::to_string(p.cascade_start);
        s += "}";
    } else {
        s += "\"first_error\":" + std::to_string(p.first_error) + ",";
        s += "\"first_error_position\":" + std::to_string(p.first_error) + ",";
        s += "\"first_error_index\":" + std::to_string(p.first_error - 1) + ",";
        s += "\"error_position\":" + std::to_string(p.first_error) + ",";
        s += "\"correct\":false,";
        s += "\"all_correct\":false,";
        s += "\"ok\":false,";
        s += "\"cascade_length\":null,";
        s += "\"cascade_start\":null,";
        s += "\"cascade\":null";
    }
    s += "}";
    return s;
}

/* Full /scan envelope.  If flattenGear > 0 the matching phase (by its k
 * value) is additionally flattened at the top level and nested under "phase". */
inline std::string scanEnvelope(const Request &req, const rc_phase_result_t *phases,
                                int count, int flattenGear) {
    std::string s;
    s += "{";
    s += "\"ok\":true,";
    s += "\"service\":\"rc-phase-scan\",";
    s += "\"version\":\"" + std::string(rc_version()) + "\",";
    s += "\"bits\":" + minijson::qstr(req.bits) + ",";
    s += "\"bitstring\":" + minijson::qstr(req.bits) + ",";
    s += "\"n\":" + std::to_string(req.bits.size()) + ",";
    s += "\"length\":" + std::to_string(req.bits.size()) + ",";
    s += "\"T\":" + minijson::num(req.T) + ",";
    s += "\"bit_width\":" + minijson::num(req.T) + ",";
    s += "\"phase_count\":" + std::to_string(count) + ",";
    s += "\"phases\":[";
    for (int i = 0; i < count; ++i) {
        if (i) s += ",";
        s += phaseJson(phases[i]);
    }
    s += "]";
    if (flattenGear > 0) {
        const rc_phase_result_t *fp = nullptr;
        for (int i = 0; i < count; ++i) {
            if (phases[i].k == flattenGear) { fp = &phases[i]; break; }
        }
        if (fp == nullptr && count == 1) fp = &phases[0];
        if (fp != nullptr) {
            const rc_phase_result_t &p = *fp;
            s += ",\"k\":" + std::to_string(p.k);
            s += ",\"phase\":" + phaseJson(p);
            s += ",\"last_voltage\":" + minijson::num(p.last_voltage);
            s += ",\"first_error\":";
            if (p.first_error == 0) s += "null"; else s += std::to_string(p.first_error);
            s += ",\"correct\":" + std::string(p.correct ? "true" : "false");
            s += ",\"cascade_length\":" + std::to_string(p.cascade_length);
            s += ",\"cascade_start\":" + std::to_string(p.cascade_start);
        }
    }
    s += "}";
    return s;
}

inline std::string errorJson(int httpStatus, const std::string &code, const std::string &message) {
    (void)httpStatus;
    return "{\"ok\":false,\"error\":{\"code\":" + minijson::qstr(code) +
           ",\"message\":" + minijson::qstr(message) + "}}";
}

}  // namespace rcapi

#endif
