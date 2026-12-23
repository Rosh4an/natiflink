/* Time from "decoded" to "on the panel", from the compositor's own feedback. */
#include <string.h>
#include <time.h>
#include <wayland-client.h>
#include "presentation-time.h"
#include "nl.h"

static struct wp_presentation *presentation;
static struct wl_registry *registry;
static struct wl_surface *surface;
static clockid_t clockId = CLOCK_MONOTONIC;
static PresentStats stats;
static struct wl_callback *latch;
static int64_t latchSince;
static int seen, late, window = 30;
typedef struct { struct wp_presentation_feedback *feedback; int64_t ready, swapped; } Pending;

int64_t PresentNow(void) {
    struct timespec t;
    clock_gettime(clockId, &t);
    return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}
static void SyncOutput(void *data, struct wp_presentation_feedback *f, struct wl_output *output) {
    (void)data; (void)f; (void)output;
}
static void Presented(void *data, struct wp_presentation_feedback *f, uint32_t hi, uint32_t lo, uint32_t ns,
                      uint32_t refresh, uint32_t seqHi, uint32_t seqLo, uint32_t flags) {
    (void)seqHi; (void)seqLo;
    Pending *p = data;
    int64_t at = (int64_t)(((uint64_t)hi << 32) | lo) * 1000000000 + ns;
    int64_t period = refresh ? refresh : 1000000000 / SDL_max(cfg.fps, 30); /* 0: variable refresh */
    static int64_t last;
    if (last && at - last > period * 3 / 2 && at - last < 500000000)
        stats.repeats += (int)((at - last + period / 2) / period) - 1;
    last = at;
    seen++;
    late += at - p->ready > period + 5500000;
    stats.shown++;
    stats.waitMs += (double)(at - p->swapped) / 1e6;
    stats.totalMs += (double)(at - p->ready) / 1e6;
    if (flags & WP_PRESENTATION_FEEDBACK_KIND_ZERO_COPY) stats.direct++;
    wp_presentation_feedback_destroy(f);
    SDL_free(p);
}
static void Discarded(void *data, struct wp_presentation_feedback *f) {
    stats.discarded++;
    wp_presentation_feedback_destroy(f);
    SDL_free(data);
}
static const struct wp_presentation_feedback_listener feedbackListener = {SyncOutput, Presented, Discarded};

static void Clock(void *data, struct wp_presentation *p, uint32_t id) { (void)data; (void)p; clockId = (clockid_t)id; }
static const struct wp_presentation_listener presentationListener = {Clock};
static void Global(void *data, struct wl_registry *r, uint32_t name, const char *interface, uint32_t version) {
    (void)data; (void)version;
    if (strcmp(interface, wp_presentation_interface.name)) return;
    presentation = wl_registry_bind(r, name, &wp_presentation_interface, 1);
    wp_presentation_add_listener(presentation, &presentationListener, NULL);
}
static void Removed(void *data, struct wl_registry *r, uint32_t name) { (void)data; (void)r; (void)name; }
static const struct wl_registry_listener registryListener = {Global, Removed};

void PresentInit(SDL_Window *window) {
    SDL_PropertiesID props = SDL_GetWindowProperties(window);
    struct wl_display *display = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, NULL);
    surface = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, NULL);
    if (!display || !surface) return;
    registry = wl_display_get_registry(display); /* SDL dispatches this queue */
    wl_registry_add_listener(registry, &registryListener, NULL);
}
static void Latched(void *data, struct wl_callback *callback, uint32_t time) {
    (void)data; (void)time;
    wl_callback_destroy(callback);
    latch = NULL;
    PostEvent(EV_FRAME, NULL); /* wake the loop: the next frame may go */
}
static const struct wl_callback_listener latchListener = {Latched};

/* The compositor has not picked up the last frame yet; another one would replace it. */
bool PresentBusy(void) { return latch != NULL; }
/* No refresh for a while: other workspace, covered or screen off. */
bool PresentHidden(void) { return latch && PresentNow() - latchSince > 100000000; }

/* Every frame reaches the screen a whole refresh later than it could: one is always
 * queued ahead, here or in the compositor. The host and the screen run at nearly the
 * same rate, so that never clears by itself; skipping one frame clears it. If that
 * does not help (the compositor is that slow), try less and less often. */
bool PresentShouldSkip(void) {
    if (seen < window) return false;
    bool skip = late > seen * 8 / 10;
    window = skip ? SDL_min(window * 2, 480) : 30;
    seen = late = 0;
    return skip;
}

/* Call right before the swap that shows a frame decoded at `ready` (0: a redraw). */
void PresentTrack(int64_t ready) {
    if (surface && !latch) {
        latch = wl_surface_frame(surface);
        wl_callback_add_listener(latch, &latchListener, NULL);
        latchSince = PresentNow();
    }
    if (!presentation || !ready) return;
    Pending *p = SDL_malloc(sizeof(*p));
    if (!p) return;
    p->ready = ready;
    p->swapped = PresentNow();
    p->feedback = wp_presentation_feedback(presentation, surface);
    wp_presentation_feedback_add_listener(p->feedback, &feedbackListener, p);
}
PresentStats PresentTakeStats(void) {
    PresentStats out = stats;
    stats = (PresentStats){0};
    return out;
}
void PresentQuit(void) {
    if (latch) wl_callback_destroy(latch);
    latch = NULL;
    surface = NULL;
    if (presentation) wp_presentation_destroy(presentation);
    if (registry) wl_registry_destroy(registry);
    presentation = NULL;
    registry = NULL;
}
