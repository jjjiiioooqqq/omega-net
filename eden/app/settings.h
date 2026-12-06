// Persistent settings and last view (simple key = value file next to the executable).
#pragma once
#include <map>
#include <string>

namespace eden {

class Settings {
public:
    bool load(const std::string& path);
    bool save() const;
    const std::string& path() const { return path_; }
    double num(const std::string& k, double def) const;
    std::string str(const std::string& k, const std::string& def) const;
    bool flag(const std::string& k, bool def) const { return num(k, def ? 1 : 0) != 0; }
    void set(const std::string& k, double v);
    void set(const std::string& k, const std::string& v);
    bool loaded() const { return loaded_; }

private:
    std::string path_;
    std::map<std::string, std::string> kv_;
    bool loaded_ = false;
};

}  // namespace eden
