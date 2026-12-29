// x87test.c - loads the same DLL twice, translates one of them and compares the results bit for bit
#include "../x87.h"
#include <stdio.h>
#include <xmmintrin.h>
typedef void (*Fn)(const float*, float*, int);
enum { N = 4096 };
static float in[N], a[N], b[N];
int main(void)
{
    static const char* name[] = { "t_filter", "t_clip", "t_int", "t_calls", "t_deep", "t_misc", "t_switch", "t_mode", "t_lib", "t_tiny", "t_flags", "t_type" };
    static const unsigned short cws[] = { 0x27F, 0xC7F, 0x07F, 0x67F, 0xE7F, 0x37F };   // Windows, Nexus, then settings left to the x87 code
    HMODULE x = LoadLibraryA("x87a.dll"), y = LoadLibraryA("x87b.dll");
    X87Stats s; int bad = 0;
    if (!x || !y) { puts("DLL?"); return 2; }
    x87_accelerate(y, &s);
    printf("%d fonctions converties sur %d\n", s.translated, s.candidates);
    srand(1);
    for (int i = 0; i < N; i++) in[i] = (float)(rand() - 16384) / 6000.0f;
    in[5] = 0.25f; in[6] = 0; in[7] = 1.0f;
    for (int k = 0; k < 12; k++) {
        Fn f = (Fn)(void*)GetProcAddress(x, name[k]), g = (Fn)(void*)GetProcAddress(y, name[k]);
        int jump = *(uint8_t*)(void*)g == 0xE9;
        if (!jump && k != 6) {                                             // t_switch: gcc keeps its table outside the code, so it stays x87
            printf("%s : pas convertie\n", name[k]); bad++; }
        for (int c = 0; c < 6; c++) {
            unsigned short old = 0x37F, sw; unsigned mx = _mm_getcsr();
            __asm__ volatile("fldcw %0" :: "m"(cws[c])); f(in, a, N); g(in, b, N);
            __asm__ volatile("fnstsw %0" : "=m"(sw)); __asm__ volatile("fldcw %0" :: "m"(old));
            int d = 0; for (int i = 0; i < N; i++) d += memcmp(&a[i], &b[i], 4) != 0;
            if (d || (sw >> 11 & 7) || _mm_getcsr() >> 6 != mx >> 6) { printf("%s mode %x : %d differences, pile %d\n", name[k], cws[c], d, sw >> 11 & 7); bad++;
                for (int i = 0, q = 0; i < N && q < 3; i++) if (memcmp(&a[i], &b[i], 4)) { printf("   [%d] %.9g : %.9g / %.9g\n", i, in[i], a[i], b[i]); q++; } }
        }
    }
    puts(bad ? "ECHEC" : "x87 : TOUT EST BON");
    return bad != 0;
}
