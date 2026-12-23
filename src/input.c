/* Keyboard, mouse, touch and host cursor. Gamepads use IHSlib's HID provider. */
#include <math.h>
#include <string.h>
#include "nl.h"

static bool keys[SDL_SCANCODE_COUNT];
static Uint32 buttons;
static bool relative, hostHidden;
static float restX, restY;
static struct { uint64_t id; SDL_Cursor *cursor; } cursors[64];
static int cursorNext;
static uint64_t cursorWanted;

/* ---- session thread: forward to the main thread ---- */
static bool SetCursor(IHS_Session *session, uint64_t id, void *context) {
    (void)session;
    uint64_t *copy = SDL_malloc(sizeof(id));
    *copy = id;
    PostEvent(EV_CURSOR_SET, copy);
    /* The table belongs to the main thread; track what was requested here. */
    static uint64_t seen[SDL_arraysize(cursors)];
    static int count;
    static IHS_Session *owner;
    (void)context;
    if (owner != session) { owner = session; count = 0; memset(seen, 0, sizeof(seen)); }
    for (int i = 0; i < SDL_min(count, (int)SDL_arraysize(seen)); i++) if (seen[i] == id) return true;
    seen[count++ % SDL_arraysize(seen)] = id;
    return false;
}
static void CursorImage(IHS_Session *session, const IHS_StreamInputCursorImage *image, void *context) {
    (void)session; (void)context;
    if (image->width <= 0 || image->height <= 0 || image->width > 512 || image->height > 512 ||
        image->imageLen != (size_t)image->width * image->height * 4) return;
    IHS_StreamInputCursorImage *copy = SDL_malloc(sizeof(*copy) + image->imageLen);
    if (!copy) return;
    *copy = *image;
    memcpy(copy + 1, image->image, image->imageLen);
    copy->image = (uint8_t *)(copy + 1);
    PostEvent(EV_CURSOR_IMAGE, copy);
}
static void ShowCursor(IHS_Session *session, float x, float y, void *context) {
    (void)session; (void)x; (void)y; (void)context;
    PostEvent(EV_CURSOR_SHOW, NULL);
}
static void HideCursor(IHS_Session *session, void *context) {
    (void)session; (void)context;
    PostEvent(EV_CURSOR_HIDE, NULL);
}
const IHS_StreamInputCallbacks inputCallbacks = {
    .setCursor = SetCursor, .cursorImage = CursorImage, .showCursor = ShowCursor, .hideCursor = HideCursor};

/* ---- main thread ---- */
static void ApplyMouse(SDL_Window *window, bool on) {
    if (relative == on) return;
    relative = on;
    restX = restY = 0;
    SDL_SetWindowRelativeMouseMode(window, on);
}
void InputToggleRelative(SDL_Window *window) {
    cfg.mouse = relative ? MOUSE_ABSOLUTE : MOUSE_RELATIVE;
    ApplyMouse(window, !relative);
}
void InputReset(SDL_Window *window) {
    memset(keys, 0, sizeof(keys));
    buttons = 0;
    hostHidden = false;
    SDL_SetCursor(SDL_GetDefaultCursor());
    for (size_t i = 0; i < SDL_arraysize(cursors); i++) {
        SDL_DestroyCursor(cursors[i].cursor);
        cursors[i].cursor = NULL;
        cursors[i].id = 0;
    }
    cursorNext = 0;
    ApplyMouse(window, false);
}
static IHS_StreamInputMouseButton Button(int button) {
    switch (button) {
        case SDL_BUTTON_LEFT: return IHS_MOUSE_BUTTON_LEFT;
        case SDL_BUTTON_RIGHT: return IHS_MOUSE_BUTTON_RIGHT;
        case SDL_BUTTON_MIDDLE: return IHS_MOUSE_BUTTON_MIDDLE;
        case SDL_BUTTON_X1: return IHS_MOUSE_BUTTON_X1;
        default: return IHS_MOUSE_BUTTON_X2;
    }
}
/* Nothing may stay pressed on the host once we stop looking at the keyboard. */
void InputRelease(IHS_Session *session) {
    for (int i = 0; i < SDL_SCANCODE_COUNT; i++)
        if (keys[i]) { keys[i] = false; IHS_SessionSendKeyUp(session, i); }
    for (int b = 1; b <= 5; b++)
        if (buttons & SDL_BUTTON_MASK(b)) IHS_SessionSendMouseUp(session, Button(b));
    buttons = 0;
}
static SDL_FPoint ToVideo(float x, float y) {
    SDL_FRect r = RenderVideoRect();
    SDL_FPoint p = {r.w > 0 ? (x - r.x) / r.w : 0, r.h > 0 ? (y - r.y) / r.h : 0};
    return (SDL_FPoint){SDL_clamp(p.x, 0.f, 1.f), SDL_clamp(p.y, 0.f, 1.f)};
}
static void ShowWanted(void) {
    for (size_t i = 0; i < SDL_arraysize(cursors); i++)
        if (cursors[i].cursor && cursors[i].id == cursorWanted) { SDL_SetCursor(cursors[i].cursor); return; }
}

void InputEvent(IHS_Session *session, SDL_Window *window, const SDL_Event *e) {
    if (e->type == EV_CURSOR_IMAGE) {
        IHS_StreamInputCursorImage *image = e->user.data1;
        SDL_Surface *surface = SDL_CreateSurfaceFrom(image->width, image->height, SDL_PIXELFORMAT_ARGB8888,
                                                     (void *)image->image, image->width * 4);
        SDL_Cursor *cursor = surface ? SDL_CreateColorCursor(surface, SDL_clamp(image->hotX, 0, image->width - 1),
                                                             SDL_clamp(image->hotY, 0, image->height - 1)) : NULL;
        SDL_DestroySurface(surface);
        if (cursor) {
            int slot = cursorNext++ % (int)SDL_arraysize(cursors);
            if (cursors[slot].cursor) SDL_DestroyCursor(cursors[slot].cursor);
            cursors[slot].cursor = cursor;
            cursors[slot].id = image->cursorId;
            ShowWanted();
        }
        SDL_free(image);
        return;
    }
    if (e->type == EV_CURSOR_SET) {
        cursorWanted = *(uint64_t *)e->user.data1;
        SDL_free(e->user.data1);
        ShowWanted();
        return;
    }
    if (e->type == EV_CURSOR_SHOW || e->type == EV_CURSOR_HIDE) {
        /* A game that hides the pointer wants raw movement. */
        hostHidden = e->type == EV_CURSOR_HIDE;
        if (cfg.mouse == MOUSE_AUTO) ApplyMouse(window, hostHidden);
        return;
    }
    if (!session) return;
    switch (e->type) {
        case SDL_EVENT_KEY_DOWN:
            if (e->key.repeat || e->key.scancode == SDL_SCANCODE_UNKNOWN) break;
            keys[e->key.scancode] = true;
            IHS_SessionSendKeyDown(session, e->key.scancode); /* SDL scancodes are USB HID usages */
            break;
        case SDL_EVENT_KEY_UP:
            if (!keys[e->key.scancode]) break;
            keys[e->key.scancode] = false;
            IHS_SessionSendKeyUp(session, e->key.scancode);
            break;
        case SDL_EVENT_MOUSE_MOTION:
            if (relative) {
                restX += e->motion.xrel;
                restY += e->motion.yrel;
                int dx = (int)truncf(restX), dy = (int)truncf(restY);
                restX -= (float)dx;
                restY -= (float)dy;
                if (dx || dy) IHS_SessionSendMouseMovement(session, dx, dy);
            } else {
                SDL_FPoint p = ToVideo(e->motion.x, e->motion.y);
                IHS_SessionSendMousePosition(session, p.x, p.y);
            }
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (e->button.button < 1 || e->button.button > 5) break;
            if (!relative) {
                SDL_FPoint p = ToVideo(e->button.x, e->button.y);
                IHS_SessionSendMousePosition(session, p.x, p.y);
            }
            if (e->button.down) {
                buttons |= SDL_BUTTON_MASK(e->button.button);
                IHS_SessionSendMouseDown(session, Button(e->button.button));
            } else {
                buttons &= ~SDL_BUTTON_MASK(e->button.button);
                IHS_SessionSendMouseUp(session, Button(e->button.button));
            }
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            for (int i = SDL_min(SDL_abs(e->wheel.integer_y), 10); i > 0; i--)
                IHS_SessionSendMouseWheel(session, e->wheel.integer_y > 0 ? IHS_MOUSE_WHEEL_UP : IHS_MOUSE_WHEEL_DOWN);
            for (int i = SDL_min(SDL_abs(e->wheel.integer_x), 10); i > 0; i--)
                IHS_SessionSendMouseWheel(session, e->wheel.integer_x > 0 ? IHS_MOUSE_WHEEL_RIGHT : IHS_MOUSE_WHEEL_LEFT);
            break;
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED: {
            if (!cfg.touch) break;
            int w, h;
            SDL_GetWindowSize(window, &w, &h);
            SDL_FPoint p = ToVideo(e->tfinger.x * (float)w, e->tfinger.y * (float)h);
            if (e->type == SDL_EVENT_FINGER_DOWN) IHS_SessionSendTouchDown(session, e->tfinger.fingerID, p.x, p.y);
            else if (e->type == SDL_EVENT_FINGER_MOTION) IHS_SessionSendTouchMotion(session, e->tfinger.fingerID, p.x, p.y);
            else IHS_SessionSendTouchUp(session, e->tfinger.fingerID, p.x, p.y);
            break;
        }
        case SDL_EVENT_WINDOW_FOCUS_LOST: InputRelease(session); break;
        default: break;
    }
}
