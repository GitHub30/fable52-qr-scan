// Randomised test of the errors-and-erasures Reed-Solomon decoder.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#include "internal.h"

static uint8_t gexp[512], glog[256];
static uint8_t mul(uint8_t a, uint8_t b) { return (a && b) ? gexp[glog[a] + glog[b]] : 0; }

// systematic encoder, generator roots a^0..a^(nsym-1)
static void encode(std::vector<uint8_t>& cw, int k, int nsym) {
    std::vector<uint8_t> gen(nsym + 1, 0);
    gen[0] = 1;
    for (int i = 0; i < nsym; i++)
        for (int j = i + 1; j >= 1; j--) gen[j] ^= mul(gen[j - 1], gexp[i]);
    // gen is monic with gen[0] the leading coefficient
    std::vector<uint8_t> rem(nsym, 0);
    for (int i = 0; i < k; i++) {
        uint8_t f = cw[i] ^ rem[0];
        for (int j = 0; j < nsym - 1; j++) rem[j] = rem[j + 1] ^ mul(f, gen[j + 1]);
        rem[nsym - 1] = mul(f, gen[nsym]);
    }
    for (int i = 0; i < nsym; i++) cw[k + i] = rem[i];
}

int main() {
    int x = 1;
    for (int i = 0; i < 255; i++) {
        gexp[i] = (uint8_t)x;
        glog[x] = (uint8_t)i;
        x <<= 1;
        if (x & 0x100) x ^= 0x11D;
    }
    for (int i = 255; i < 512; i++) gexp[i] = gexp[i - 255];

    std::mt19937 rng(1234);
    int fails = 0, cases = 0, falseAccept = 0, overload = 0;
    for (int iter = 0; iter < 20000; iter++) {
        int nsym = 7 + rng() % 24;
        int k = 5 + rng() % (255 - nsym - 5);
        int n = k + nsym;
        std::vector<uint8_t> cw(n), orig;
        for (int i = 0; i < k; i++) cw[i] = (uint8_t)rng();
        encode(cw, k, nsym);
        orig = cw;
        int margin = (iter & 1) ? 3 : 0;
        int ne = margin ? (int)(rng() % (nsym - margin + 1)) : 0;
        int maxErr = (nsym - margin - ne) / 2;
        bool over = (iter % 10 == 0);
        int nerr = over ? maxErr + 1 + (int)(rng() % 3) : (int)(rng() % (maxErr + 1));
        std::vector<int> pos(n);
        for (int i = 0; i < n; i++) pos[i] = i;
        std::shuffle(pos.begin(), pos.end(), rng);
        std::vector<int> eras(pos.begin(), pos.begin() + ne);
        for (int i = 0; i < ne; i++)
            if (rng() & 1) cw[pos[i]] ^= (uint8_t)(1 + rng() % 255);  // erased, maybe wrong
        for (int i = 0; i < nerr && ne + i < n; i++) cw[pos[ne + i]] ^= (uint8_t)(1 + rng() % 255);
        int r = fqr::rsDecode(cw.data(), n, nsym, eras.data(), ne, margin);
        if (over) {
            overload++;
            if (r >= 0 && cw != orig) falseAccept++;
        } else {
            cases++;
            if (r < 0 || cw != orig) fails++;
        }
    }
    printf("rs: %d/%d correctable cases failed; %d/%d overloaded words mis-corrected\n", fails, cases,
           falseAccept, overload);
    return fails ? 1 : 0;
}
