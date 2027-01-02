// ============================================================
// Names.cpp —— 个体名称 / 政体与计划名称（纯函数，确定性，无 rng 流副作用）
// ============================================================
#include <col/Common.hpp>
#include <cstring>

namespace col {

namespace {
uint64_t mix(uint64_t h) {
    h ^= h >> 30; h *= 0xBF58476D1CE4E5B9ull;
    h ^= h >> 27; h *= 0x94D049BB133111EBull;
    return h ^ (h >> 31);
}
const char* const kSurnames[] = {
    "沈", "林", "苏", "陆", "顾", "许", "江", "叶", "程", "宋",
    "温", "唐", "秦", "白", "柳", "裴", "萧", "周", "陈", "云"
};
const char* const kGiven[] = {
    "砚", "舟", "禾", "宁", "岚", "野", "溪", "言", "初", "棠",
    "珩", "芷", "屿", "澈", "柯", "遥", "荞", "昀", "栖", "澈",
    "桑", "沐", "原", "岑", "窈", "川", "黎", "简", "乔", "霁"
};
const char* const kWestern[] = {
    "Aldric", "Mira", "Torren", "Selin", "Bram", "Ilya", "Coren", "Vesa",
    "Darian", "Nola", "Elric", "Sable", "Orin", "Lyra", "Fenn", "Rhea",
    "Kael", "Anya", "Rowan", "Tessa", "Jorin", "Maren", "Silas", "Eira"
};
}

std::string makeAgentName(uint64_t seed, uint16_t look, int id, NameStyle style) {
    const uint64_t h = mix(seed ^ (static_cast<uint64_t>(look) << 16)
                          ^ (static_cast<uint64_t>(id) * 0x9E3779B97F4A7C15ull));
    if (style == NameStyle::Western) {
        const char* first = kWestern[h % (sizeof(kWestern) / sizeof(kWestern[0]))];
        return std::string(first) + " #" + std::to_string(id);
    }
    const char* sur = kSurnames[(h >> 8) % (sizeof(kSurnames) / sizeof(kSurnames[0]))];
    const char* g1 = kGiven[(h >> 20) % (sizeof(kGiven) / sizeof(kGiven[0]))];
    // 约半数取双字名，让名册不至于全是单字；仍是纯哈希派生
    if ((h >> 40) & 1u) {
        const char* g2 = kGiven[(h >> 48) % (sizeof(kGiven) / sizeof(kGiven[0]))];
        if (std::strcmp(g1, g2) != 0) return std::string(sur) + g1 + g2;
    }
    return std::string(sur) + g1;
}

const char* nameStyleName(NameStyle s) {
    switch (s) {
        case NameStyle::Chinese: return "中文姓名";
        case NameStyle::Western: return "西式名+代号";
        default: return "未知";
    }
}
const char* regimeName(Regime r) {
    switch (r) {
        case Regime::Hereditary: return "世袭首领制";
        case Regime::Elective:   return "据点选举制";
        default: return "未知";
    }
}
const char* planName(PlanType p) {
    switch (p) {
        case PlanType::Food:    return "屯粮增产";
        case PlanType::Housing: return "扩建居所";
        case PlanType::Stone:   return "开采石料";
        case PlanType::Timber:  return "储备木材";
        case PlanType::Morale:  return "休养抚众";
        default: return "无计划";
    }
}

} // namespace col
