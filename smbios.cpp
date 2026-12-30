#include "sys.h"
#include <cstring>
#include <map>

static unsigned word(const unsigned char *p) { return p[0] | (p[1] << 8); }

std::string describeStick(const unsigned char *r, size_t size) {
    if (size < 0x15 || r[0] != 17 || r[1] < 0x15 || r[1] > size) return "";
    size_t length = r[1];
    uint64_t mb = word(r + 0x0C);
    if (mb == 0 || mb == 0xFFFF) return "";            // empty slot or unknown
    if (mb == 0x7FFF && length >= 0x20) mb = word(r + 0x1C) | (uint64_t(word(r + 0x1E) & 0x7FFF) << 16);
    else if (mb & 0x8000) mb = (mb & 0x7FFF) / 1024;

    auto text = [&](size_t offset) -> std::string {    // strings follow the record
        if (offset >= length || r[offset] == 0) return "";
        size_t pos = length;
        for (int i = 1; pos < size && r[pos]; i++) {
            size_t n = strnlen(reinterpret_cast<const char *>(r + pos), size - pos);
            if (i == r[offset]) {
                std::string s(reinterpret_cast<const char *>(r + pos), n);
                while (!s.empty() && s.back() == ' ') s.pop_back();
                return s;
            }
            pos += n + 1;
        }
        return "";
    };

    std::string out;
    auto add = [&](const std::string &s) { if (!s.empty()) out += (out.empty() ? "" : " ") + s; };
    add(text(0x17));                                   // maker
    add(text(0x1A));                                   // part number
    add(std::to_string((mb + 512) / 1024) + " GB");
    if (length >= 0x17 && word(r + 0x15) != 0 && word(r + 0x15) != 0xFFFF)
        add(std::to_string(word(r + 0x15)) + " MT/s");
    return out;
}

std::string joinSticks(const std::vector<std::string> &sticks) {
    std::map<std::string, int> counts;
    for (auto &s : sticks) if (!s.empty()) counts[s]++;
    std::string out;
    for (auto &c : counts)
        out += (out.empty() ? "" : "\n") + std::to_string(c.second) + " x " + c.first;
    return out;
}
