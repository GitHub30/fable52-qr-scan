// fqr_cli: decode QR codes from binary PGM (P5) files.
//   fqr_cli [-e effort] [-m] [-t repeat] image.pgm...
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "fqr.h"

static bool readPgm(const char* path, std::vector<uint8_t>& px, int& w, int& h) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    char magic[3] = {0};
    int maxv = 0;
    bool ok = fscanf(f, "%2s", magic) == 1 && !strcmp(magic, "P5");
    for (int i = 0, *dst[3] = {&w, &h, &maxv}; ok && i < 3; i++) {
        int ch;
        while ((ch = fgetc(f)) != EOF) {  // skip whitespace and comments
            if (ch == '#') while ((ch = fgetc(f)) != EOF && ch != '\n') {}
            else if (ch > ' ') { ungetc(ch, f); break; }
        }
        ok = fscanf(f, "%d", dst[i]) == 1;
    }
    ok = ok && maxv == 255 && w > 0 && h > 0 && fgetc(f) != EOF;
    if (ok) {  // the pixel data must really be there before memory is reserved for it
        long pos = ftell(f);
        ok = pos >= 0 && fseek(f, 0, SEEK_END) == 0;
        long end = ok ? ftell(f) : -1;
        ok = ok && end >= pos && (unsigned long long)w * (unsigned long long)h <= (unsigned long long)(end - pos) &&
             fseek(f, pos, SEEK_SET) == 0;
    }
    if (ok) {
        px.resize((size_t)w * h);
        ok = fread(px.data(), 1, px.size(), f) == px.size();
    }
    fclose(f);
    return ok;
}

int main(int argc, char** argv) {
    fqr::Options opt;
    int repeat = 1, found = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-e") && i + 1 < argc) { opt.effort = atoi(argv[++i]); continue; }
        if (!strcmp(argv[i], "-t") && i + 1 < argc) { repeat = atoi(argv[++i]); continue; }
        if (!strcmp(argv[i], "-m")) { opt.multi = true; continue; }
        std::vector<uint8_t> px;
        int w = 0, h = 0;
        if (!readPgm(argv[i], px, w, h)) {
            fprintf(stderr, "%s: cannot read (binary PGM expected)\n", argv[i]);
            continue;
        }
        std::vector<fqr::Result> res;
        auto t0 = std::chrono::steady_clock::now();
        for (int r = 0; r < repeat; r++) res = fqr::scan(px.data(), w, h, w, opt);
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / repeat;
        printf("%s: %zu symbol(s), %.3f ms\n", argv[i], res.size(), ms);
        for (const auto& r : res) {
            printf("  %c%d-%c mask %d%s%s: ", r.micro ? 'M' : 'v', r.version, r.ecLevel, r.mask,
                   r.mirrored ? " mirrored" : "", r.inverted ? " inverted" : "");
            fwrite(r.bytes.data(), 1, r.bytes.size(), stdout);
            printf("\n");
            found++;
        }
    }
    return found ? 0 : 1;
}
