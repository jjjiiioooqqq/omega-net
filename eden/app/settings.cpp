#include "settings.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace eden {

bool Settings::load(const std::string& path) {
    path_ = path;
    std::ifstream in(path);
    if (!in) return false;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        auto trim = [](std::string s) {
            size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
            return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
        };
        kv_[trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
    }
    loaded_ = true;
    return true;
}

bool Settings::save() const {
    if (path_.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path_).parent_path(), ec);
    std::string tmp = path_ + ".tmp";
    {
        std::ofstream out(tmp);
        if (!out) return false;
        out << "# EDEN Planetary Workbench settings (written on exit)\n";
        for (auto& [k, v] : kv_) out << k << " = " << v << "\n";
    }
    std::filesystem::rename(tmp, path_, ec);
    return !ec;
}

double Settings::num(const std::string& k, double def) const {
    auto it = kv_.find(k);
    if (it == kv_.end()) return def;
    char* end = nullptr;
    double v = std::strtod(it->second.c_str(), &end);
    return end == it->second.c_str() ? def : v;
}

std::string Settings::str(const std::string& k, const std::string& def) const {
    auto it = kv_.find(k);
    return it == kv_.end() ? def : it->second;
}

void Settings::set(const std::string& k, double v) {
    char b[64];
    std::snprintf(b, sizeof b, "%.12g", v);
    kv_[k] = b;
}

void Settings::set(const std::string& k, const std::string& v) { kv_[k] = v; }

}  // namespace eden
