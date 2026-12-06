#include "eden/names.h"

#include "eden/noise.h"

namespace eden {

namespace {
const char* kStart[] = {"Ae", "Bel", "Cor", "Dra", "El", "Fen", "Gal", "Hol", "Ir", "Jas", "Kel", "Lun", "Mor", "Nyl",
                        "Or", "Pell", "Quor", "Ras", "Sel", "Tav", "Ul", "Ves", "Wyn", "Xan", "Yr", "Zel", "Ash", "Brin",
                        "Cael", "Dun", "Esk", "Fal", "Gry", "Hes", "Isk", "Kor", "Lyr", "Mae", "Nor", "Oss", "Pyr", "Rhe",
                        "Sil", "Thal", "Umb", "Val", "Wey", "Ys"};
const char* kMid[] = {"a", "e", "i", "o", "u", "ae", "ia", "or", "en", "ar", "il", "un", "ey", "au", "ir", "ol"};
const char* kEnd[] = {"mar", "dell", "wick", "holm", "ra", "vane", "stead", "mere", "fall", "gard", "lin", "thorn",
                      "spire", "reach", "moor", "haven", "crest", "ford", "vale", "brook", "keep", "rest", "ton",
                      "dor", "is", "eth", "ane", "ora", "ux", "en"};
const char* kRiverEnd[] = {"wash", "run", "flow", "drift", "ane", "ora", "ell", "uin", "is", "ar"};
const char* kDistrict[] = {"Quarter", "Ward", "Terraces", "Rise", "Docks", "Market", "Gardens", "Heights", "Yards",
                           "Commons", "Arcade", "Old Town", "Canals", "Foundry", "Spires", "Court"};
const char* kStreet[] = {"Way", "Row", "Lane", "Street", "Walk", "Causeway", "Run", "Avenue", "Steps", "Crescent"};
template <size_t N>
const char* pick(const char* (&arr)[N], uint64_t h) {
    return arr[h % N];
}
}  // namespace

std::string placeName(uint64_t seed, uint64_t key) {
    uint64_t h = hashCombine(seed ^ 0x9A3E11ULL, key);
    std::string s = pick(kStart, h);
    h = mix64(h);
    if (h % 3 == 0) {
        s += pick(kMid, h >> 8);
        h = mix64(h);
    }
    s += pick(kEnd, h >> 4);
    return s;
}

std::string riverName(uint64_t seed, uint64_t key) {
    uint64_t h = hashCombine(seed ^ 0x51CE11ULL, key);
    std::string s = pick(kStart, h);
    h = mix64(h);
    s += pick(kRiverEnd, h >> 3);
    return s + " River";
}

std::string districtName(uint64_t seed, uint64_t key) {
    uint64_t h = hashCombine(seed ^ 0xD15ULL, key);
    std::string s = pick(kStart, h);
    s += pick(kEnd, mix64(h) >> 5);
    return s + " " + pick(kDistrict, mix64(h + 7));
}

std::string streetName(uint64_t seed, uint64_t key) {
    uint64_t h = hashCombine(seed ^ 0x57EEULL, key);
    std::string s = pick(kStart, h);
    s += pick(kMid, mix64(h) >> 7);
    return s + " " + pick(kStreet, mix64(h + 3));
}

}  // namespace eden
