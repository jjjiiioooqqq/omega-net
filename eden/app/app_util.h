// Small formatting and geometry helpers shared by the workbench source files.
#pragma once
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>

#include "eden/planet.h"

namespace eden {

inline std::string strf(const char* f, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    return buf;
}

// 24.0000° S, 114.0000° E
inline std::string fmtLatLon(double lat, double lon, int decimals = 4) {
    lon = wrapLongitude(lon);
    return strf("%.*f° %c, %.*f° %c", decimals, std::fabs(lat), lat < 0 ? 'S' : 'N', decimals, std::fabs(lon),
                lon < 0 ? 'W' : 'E');
}

// 24°00'00.0"S 114°00'00.0"E
inline std::string fmtDms(double lat, double lon) {
    auto one = [](double v, char pos, char neg) {
        double a = std::fabs(v);
        int d = int(a);
        double mf = (a - d) * 60.0;
        int m = int(mf);
        double s = (mf - m) * 60.0;
        if (s >= 59.95) { s = 0; if (++m == 60) { m = 0; ++d; } }
        return strf("%d°%02d'%04.1f\"%c", d, m, s, v < 0 ? neg : pos);
    };
    return one(lat, 'N', 'S') + " " + one(wrapLongitude(lon), 'E', 'W');
}

inline std::string fmtDistance(double m) {
    double a = std::fabs(m);
    if (a >= 1.0e6) return strf("%.0f km", m / 1000.0);
    if (a >= 1.0e4) return strf("%.1f km", m / 1000.0);
    if (a >= 1000.0) return strf("%.2f km", m / 1000.0);
    if (a >= 10.0) return strf("%.0f m", m);
    return strf("%.1f m", m);
}

inline std::string fmtBytes(double b) {
    if (b >= double(1ull << 30)) return strf("%.2f GiB", b / double(1ull << 30));
    if (b >= double(1ull << 20)) return strf("%.1f MiB", b / double(1ull << 20));
    if (b >= 1024.0) return strf("%.1f KiB", b / 1024.0);
    return strf("%.0f B", b);
}

// Round "nice" length (1, 2, 5 x 10^n) not exceeding maxLen.
inline double niceLength(double maxLen) {
    if (maxLen <= 0) return 0;
    double p = std::pow(10.0, std::floor(std::log10(maxLen)));
    double m = maxLen / p;
    double n = m >= 5 ? 5 : (m >= 2 ? 2 : 1);
    return n * p;
}

inline std::string jsonEscape(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) o += strf("\\u%04x", c);
                else o += char(c);
        }
    }
    return o;
}

}  // namespace eden
