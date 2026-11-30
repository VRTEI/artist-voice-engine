// g++ -std=c++20 -O2 tests/analyzer_test.cpp && ./a.out file1.wav file2.wav ...
#include <cstdio>
#include <cstring>
#include <fstream>
#include "../Source/Analysis/ReferenceAnalyzer.h"
using namespace ave;
static bool loadWav(const char* p, std::vector<float>& L, std::vector<float>& R, double& sr) {
    std::ifstream f(p, std::ios::binary); if (!f) return false;
    std::vector<unsigned char> d((std::istreambuf_iterator<char>(f)), {});
    if (d.size() < 44 || std::memcmp(&d[0], "RIFF", 4)) return false;
    int ch = 2, bits = 16, fmt = 1; size_t pos = 12, dataPos = 0, dataLen = 0;
    while (pos + 8 <= d.size()) {
        unsigned len = d[pos+4] | d[pos+5]<<8 | d[pos+6]<<16 | (unsigned)d[pos+7]<<24;
        if (!std::memcmp(&d[pos], "fmt ", 4)) { fmt = d[pos+8]|d[pos+9]<<8; ch = d[pos+10]|d[pos+11]<<8; sr = d[pos+12]|d[pos+13]<<8|d[pos+14]<<16; bits = d[pos+22]|d[pos+23]<<8; }
        if (!std::memcmp(&d[pos], "data", 4)) { dataPos = pos + 8; dataLen = std::min<size_t>(len, d.size() - dataPos); break; }
        pos += 8 + len + (len & 1);
    }
    size_t bps = bits / 8, n = dataLen / bps / ch;
    L.resize(n); R.resize(n);
    for (size_t i = 0; i < n; ++i) for (int c = 0; c < ch; ++c) {
        const unsigned char* q = &d[dataPos + (i * ch + c) * bps]; float v;
        if (fmt == 3) { float x; std::memcpy(&x, q, 4); v = x; }
        else if (bits == 16) v = (short)(q[0] | q[1] << 8) / 32768.0f;
        else if (bits == 24) v = ((int)(q[0] << 8 | q[1] << 16 | q[2] << 24) >> 8) / 8388608.0f;
        else v = (int)(q[0] | q[1] << 8 | q[2] << 16 | q[3] << 24) / 2147483648.0f;
        { if (c == 0) L[i] = v; if (c == 1 || ch == 1) R[i] = v; }
    }
    return true;
}
int main(int argc, char** argv) {
    bool json = argc > 1 && std::string(argv[1]) == "--json";
    for (int a = json ? 2 : 1; a < argc; ++a) {
        std::vector<float> L, R; double sr = 44100;
        if (!loadWav(argv[a], L, R, sr)) { std::printf("cannot read %s\n", argv[a]); continue; }
        auto m = analyzeReference(argv[a], L, R, sr);
        if (json) { std::printf("%s", argv[a]); for (auto& kv : toMap(m)) std::printf(" %s=%.3f", kv.first.c_str(), kv.second); std::printf("\n"); continue; }
        std::printf("%s\n", describe(m).c_str());
        std::vector<Suggestion> s; auto p = suggestPreset(m, "test", &s);
        for (auto& ms : p.chain) std::printf("   %-15s %s %s\n", ms.type.c_str(), ms.enabled ? "on " : "off", ms.note.c_str());
        std::printf("\n");
    }
}
