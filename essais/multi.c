// Plusieurs copies d'un plugin en même temps, au rythme réel comme dans un logiciel de musique.
//   multi <plugin.clap> <copies> <bloc> <secondes> [notes] [fenetres]
// Une seule tâche audio appelle les copies l'une après l'autre (le cas le plus dur). « occupation » = part du temps
// disponible passée à calculer et à attendre : c'est ce qu'affiche le compteur de FL Studio.
#include <dlfcn.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include "../pont/clap/clap.h"
static const clap_plugin_gui_t* gui[16];
enum { MAXI = 16, MAXB = 4096, MAXN = 16 };
static const void* h_ext(const clap_host_t* h, const char* id) { (void)h; (void)id; return 0; }
static void h_rien(const clap_host_t* h) { (void)h; }
static clap_event_note_t ev[MAXN]; static uint32_t nb;
static uint32_t ev_n(const clap_input_events_t* l) { (void)l; return nb; }
static const clap_event_header_t* ev_get(const clap_input_events_t* l, uint32_t i) { (void)l; return &ev[i].header; }
static bool ev_push(const clap_output_events_t* l, const clap_event_header_t* e) { (void)l; (void)e; return true; }
static const clap_plugin_t* c[MAXI]; static int ni, bloc, sec, notes = 4; static double tick;
static double ms(void) { return mach_absolute_time() * tick; }
static int cmp(const void* a, const void* b) { double x = *(double*)a, y = *(double*)b; return x < y ? -1 : x > y; }
static void* audio(void* u)
{
    (void)u;
    static float L[MAXB], R[MAXB]; float* ch[2] = { L, R }; float pic = 0; uint64_t emp = 1469598103934665603ull;
    double budget = bloc * 1000.0 / 44100; int nblocs = sec * 44100 / bloc, tard = 0;
    thread_time_constraint_policy_data_t tc = { (uint32_t)(budget / tick), (uint32_t)(budget * .5 / tick), (uint32_t)(budget / tick), 1 };
    thread_policy_set(mach_thread_self(), THREAD_TIME_CONSTRAINT_POLICY, (thread_policy_t)&tc, THREAD_TIME_CONSTRAINT_POLICY_COUNT);
    for (int k = 0; k < ni; k++) c[k]->start_processing(c[k]);
    double *t = calloc((size_t)nblocs, sizeof *t), total = 0, suite = ms();
    clap_input_events_t ie = { 0, ev_n, ev_get }; clap_output_events_t oe = { 0, ev_push };
    for (int i = 0; i < nblocs; i++) {
        nb = 0;
        int cycle = 44100 / bloc;                                   // un accord par seconde
        if (i % cycle == 0 || i % cycle == cycle * 3 / 4) {
            nb = (uint32_t)notes;
            for (int k = 0; k < notes; k++) {
                memset(&ev[k], 0, sizeof ev[k]);
                ev[k].header.size = sizeof ev[k]; ev[k].header.space_id = CLAP_CORE_EVENT_SPACE_ID;
                ev[k].header.type = i % cycle ? CLAP_EVENT_NOTE_OFF : CLAP_EVENT_NOTE_ON;
                ev[k].key = (int16_t)(48 + k * 4); ev[k].velocity = 0.8; ev[k].note_id = -1;
            }
        }
        double a = ms();
        for (int k = 0; k < ni; k++) {
            clap_audio_buffer_t bo; memset(&bo, 0, sizeof bo); bo.data32 = ch; bo.channel_count = 2;
            clap_process_t p; memset(&p, 0, sizeof p);
            p.steady_time = (int64_t)i * bloc; p.frames_count = (uint32_t)bloc; p.audio_outputs = &bo; p.audio_outputs_count = 1; p.in_events = &ie; p.out_events = &oe;
            c[k]->process(c[k], &p);
            for (int j = 0; j < bloc; j++) { uint32_t l, r; memcpy(&l, &L[j], 4); memcpy(&r, &R[j], 4); emp = (emp ^ l) * 1099511628211ull; emp = (emp ^ r) * 1099511628211ull; if (fabsf(L[j]) > pic) pic = fabsf(L[j]); }
        }
        t[i] = ms() - a; total += t[i];
        if (t[i] > budget) { tard++; if (tard <= 8) printf("  retard au bloc %d (%.1f s) : %.1f ms\n", i, i * budget / 1000, t[i]); }
        suite += budget; double n = ms(); if (suite < n) suite = n;
        mach_wait_until((uint64_t)(suite / tick));
    }
    for (int k = 0; k < ni; k++) c[k]->stop_processing(c[k]);
    qsort(t, (size_t)nblocs, sizeof *t, cmp);
    printf("%d copies, bloc %d, %d notes : occupation %.0f %%, par bloc %.2f ms (99 %% : %.2f, pire %.2f, limite %.2f), en retard %d/%d, niveau %.2f, empreinte du son %016llx\n",
           ni, bloc, notes, 100 * total / nblocs / budget, total / nblocs, t[nblocs * 99 / 100], t[nblocs - 1], budget, tard, nblocs, pic, (unsigned long long)emp);
    return 0;
}
int main(int n, char** a)
{
    if (n < 5) { puts("multi <plugin.clap> <copies> <bloc> <secondes> [notes]"); return 2; }
    mach_timebase_info_data_t tb; mach_timebase_info(&tb); tick = (double)tb.numer / tb.denom / 1e6;
    ni = atoi(a[2]); bloc = atoi(a[3]); sec = atoi(a[4]); if (n > 5) notes = atoi(a[5]);
    if (ni < 1 || ni > MAXI || bloc < 16 || bloc > MAXB || notes < 1 || notes > MAXN || sec < 1) return 2;
    char nom[512], bin[4096]; const char* b = strrchr(a[1], '/'); snprintf(nom, sizeof nom, "%s", b ? b + 1 : a[1]);
    char* pt = strrchr(nom, '.'); if (pt) *pt = 0;
    snprintf(bin, sizeof bin, "%s/Contents/MacOS/%s", a[1], nom);
    void* m = dlopen(bin, RTLD_NOW | RTLD_LOCAL); if (!m) { puts(dlerror()); return 1; }
    const clap_plugin_entry_t* e = dlsym(m, "clap_entry"); if (!e || !e->init(a[1])) return 1;
    const clap_plugin_factory_t* f = e->get_factory(CLAP_PLUGIN_FACTORY_ID);
    if (!f || f->get_plugin_count(f) < 1) { puts("plugin non chargé"); return 1; }
    static clap_host_t h = { CLAP_VERSION_INIT, 0, "multi", "PontVST", "", "1", h_ext, h_rien, h_rien, h_rien };
    for (int k = 0; k < ni; k++) {
        c[k] = f->create_plugin(f, &h, f->get_plugin_descriptor(f, 0)->id);
        if (!c[k] || !c[k]->init(c[k]) || !c[k]->activate(c[k], 44100, 1, (uint32_t)bloc)) { puts("démarrage impossible"); return 1; }
    }
    if (getenv("ATTENTE")) sleep((unsigned)atoi(getenv("ATTENTE")));
    if (n > 6 && atoi(a[6])) for (int k = 0; k < ni; k++) {             // ouvre les fenêtres des plugins
        const clap_plugin_gui_t* g = c[k]->get_extension(c[k], CLAP_EXT_GUI);
        if (!g || !g->create(c[k], CLAP_WINDOW_API_COCOA, true) || !g->show(c[k])) puts("fenêtre refusée");
        gui[k] = g;
    }
    pthread_t th; pthread_create(&th, 0, audio, 0); pthread_join(th, 0);
    for (int k = 0; k < ni; k++) { if (gui[k]) gui[k]->destroy(c[k]); c[k]->deactivate(c[k]); c[k]->destroy(c[k]); }
    e->deinit(); return 0;
}
