// SPDX-License-Identifier: LGPL-3.0-or-later
/* The launcher: see launcher.h.
 *
 * It draws from files in the game folder, so the game's art stays out of the
 * program: CampaignSelect<Name>.png with an H (selected) and a P (pressed)
 * version beside each, from MM/Interface/Menus/LevelSelect (or a Launcher
 * folder), logo.png beside them, and the Courier Prime font from MM/fonts. Whatever is missing is drawn plainly instead (SDL's own debug
 * font and flat buttons), so the launcher works with none of them. */
#include "launcher.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <vector>

#include "library/game_folder.h"
#include "library/stb_truetype.h" // the implementation is in library/stb_truetype_impl.c

namespace {

std::string Lower(std::string s)
{
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

/* Letters and digits only, in lower case: "Baz's Mod" -> "bazsmod". */
std::string Plain(const std::string& s)
{
    std::string r;
    for (char c : s)
        if (std::isalnum((unsigned char)c)) r += (char)std::tolower((unsigned char)c);
    return r;
}

/* A picture drawn on white (the logo) with the white around it made clear:
 * pixels joined to the edge through near-white ones fade out by how close to
 * white they are, so the soft glow keeps its colour and the white inside the
 * letters stays. */
void ClearWhiteBackground(SDL_Surface* s)
{
    const int w = s->w, h = s->h;
    std::vector<unsigned char> seen((size_t)w * h, 0);
    std::vector<int> todo;
    auto pixel = [&](int x, int y) { return (Uint8*)s->pixels + (size_t)y * s->pitch + 4 * (size_t)x; };
    auto push = [&](int x, int y) {
        if (x < 0 || y < 0 || x >= w || y >= h || seen[(size_t)y * w + x]) return;
        const Uint8* p = pixel(x, y);
        if (std::min(p[0], std::min(p[1], p[2])) < 150) return;
        seen[(size_t)y * w + x] = 1;
        todo.push_back(y * w + x);
    };
    for (int x = 0; x < w; x++) { push(x, 0); push(x, h - 1); }
    for (int y = 0; y < h; y++) { push(0, y); push(w - 1, y); }
    while (!todo.empty()) {
        const int at = todo.back();
        todo.pop_back();
        const int x = at % w, y = at / w;
        Uint8* p = pixel(x, y);
        const int least = std::min(p[0], std::min(p[1], p[2]));
        p[3] = (Uint8)std::max(0, std::min(255, (240 - least) * 255 / 60));
        push(x + 1, y); push(x - 1, y); push(x, y + 1); push(x, y - 1);
    }
}

SDL_Texture* LoadTexture(SDL_Renderer* r, const std::string& relative, bool clearWhite = false)
{
    unsigned int size = 0;
    void* data = game_folder_load(relative.c_str(), &size);
    if (!data) return NULL;
    SDL_Surface* surface = SDL_LoadPNG_IO(SDL_IOFromConstMem(data, size), true);
    free(data);
    if (!surface) return NULL;
    if (clearWhite) {
        SDL_Surface* rgba = SDL_ConvertSurface(surface, SDL_PIXELFORMAT_RGBA32);
        SDL_DestroySurface(surface);
        if (!rgba) return NULL;
        surface = rgba;
        ClearWhiteBackground(surface);
    }
    SDL_Texture* texture = SDL_CreateTextureFromSurface(r, surface);
    SDL_DestroySurface(surface);
    if (texture) SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR);
    return texture;
}

/* Courier Prime, drawn with stb_truetype into textures kept by text and size. */
struct Courier {
    SDL_Renderer* renderer = NULL;
    unsigned char* ttf = NULL;
    stbtt_fontinfo info;
    bool ok = false;
    std::map<std::string, SDL_Texture*> cache;

    void Load(SDL_Renderer* r)
    {
        renderer = r;
        unsigned int size = 0;
        ttf = (unsigned char*)game_folder_load("MM/fonts/CourierPrime-Bold.ttf", &size);
        if (!ttf) ttf = (unsigned char*)game_folder_load("Data/MM/fonts/CourierPrime-Bold.ttf", &size);
        if (ttf && size > 12) ok = stbtt_InitFont(&info, ttf, stbtt_GetFontOffsetForIndex(ttf, 0)) != 0;
    }
    ~Courier()
    {
        for (auto& e : cache) SDL_DestroyTexture(e.second);
        free(ttf);
    }

    /* A white texture of `text`, `px` pixels high (an em), or NULL. */
    SDL_Texture* Get(const std::string& text, int px, int* w, int* h)
    {
        if (!ok || text.empty() || px < 4) return NULL;
        const std::string key = std::to_string(px) + ":" + text;
        auto it = cache.find(key);
        if (it == cache.end()) it = cache.emplace(key, Render(text, px)).first;
        if (!it->second) return NULL;
        float fw = 0, fh = 0;
        SDL_GetTextureSize(it->second, &fw, &fh);
        *w = (int)fw;
        *h = (int)fh;
        return it->second;
    }

    SDL_Texture* Render(const std::string& text, int px)
    {
        const float scale = stbtt_ScaleForMappingEmToPixels(&info, (float)px);
        int ascent, descent, gap;
        stbtt_GetFontVMetrics(&info, &ascent, &descent, &gap);
        const int top = (int)std::ceil(ascent * scale), bottom = (int)std::ceil(-descent * scale);
        const int H = top + bottom + 2;
        int adv, lsb;
        stbtt_GetCodepointHMetrics(&info, 'M', &adv, &lsb);
        const int step = (int)std::ceil(adv * scale);
        const int W = step * (int)text.size() + 2;
        std::vector<unsigned char> cover((size_t)W * H, 0);
        for (size_t i = 0; i < text.size(); i++) {
            const int code = (unsigned char)text[i];
            int x0, y0, x1, y1;
            stbtt_GetCodepointBitmapBox(&info, code, scale, scale, &x0, &y0, &x1, &y1);
            const int gw = x1 - x0, gh = y1 - y0;
            if (gw <= 0 || gh <= 0) continue;
            std::vector<unsigned char> g((size_t)gw * gh);
            stbtt_MakeCodepointBitmap(&info, g.data(), gw, gh, gw, scale, scale, code);
            const int ox = (int)i * step + (step - gw) / 2, oy = top + y0;
            for (int y = 0; y < gh; y++)
                for (int x = 0; x < gw; x++) {
                    const int dx = ox + x, dy = oy + y;
                    if (dx < 0 || dx >= W || dy < 0 || dy >= H) continue;
                    unsigned char& d = cover[(size_t)dy * W + dx];
                    d = (unsigned char)std::max<int>(d, g[(size_t)y * gw + x]);
                }
        }
        SDL_Surface* s = SDL_CreateSurface(W, H, SDL_PIXELFORMAT_RGBA32);
        if (!s) return NULL;
        for (int y = 0; y < H; y++) {
            unsigned char* row = (unsigned char*)s->pixels + (size_t)y * s->pitch;
            for (int x = 0; x < W; x++) {
                row[4 * x] = row[4 * x + 1] = row[4 * x + 2] = 255;
                row[4 * x + 3] = cover[(size_t)y * W + x];
            }
        }
        SDL_Texture* t = SDL_CreateTextureFromSurface(renderer, s);
        SDL_DestroySurface(s);
        if (t) SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
        return t;
    }
};

/* Text centred on (cx, cy): Courier Prime when there is one, else SDL's debug
 * font. `size` is the height of a capital in pixels, about. */
void DrawText(SDL_Renderer* r, Courier& courier, float cx, float cy, float size, const std::string& text,
              Uint8 red, Uint8 green, Uint8 blue)
{
    int w = 0, h = 0;
    SDL_Texture* t = courier.Get(text, std::max(6, (int)(size * 1.4f)), &w, &h);
    if (t) {
        SDL_SetTextureColorMod(t, red, green, blue);
        SDL_FRect dst{ cx - (float)w / 2, cy - (float)h / 2, (float)w, (float)h };
        SDL_RenderTexture(r, t, NULL, &dst);
        return;
    }
    const float scale = std::max(1.0f, std::floor(size / 8.0f));
    const float tw = (float)text.size() * 8.0f * scale;
    SDL_SetRenderDrawColor(r, red, green, blue, 255);
    SDL_SetRenderScale(r, scale, scale);
    SDL_RenderDebugText(r, (cx - tw / 2) / scale, (cy - 4.0f * scale) / scale, text.c_str());
    SDL_SetRenderScale(r, 1.0f, 1.0f);
}

struct Entry {
    std::string mod;     /* "" is the original game */
    std::string label;
    SDL_Texture* art[3]; /* normal, selected, pressed; NULL without art */
    SDL_FRect rect;
    bool last;
};

/* Where the pictures may be, first found first used: the folder Pak Tool
 * unpacks them to (MM/Interface/Menus/LevelSelect, or under textures), then a
 * Launcher folder of the user's own. */
const char* const kArtFolders[] = {
    "MM/Interface/Menus/LevelSelect",
    "MM/textures/Interface/Menus/LevelSelect",
    "Data/MM/Interface/Menus/LevelSelect",
    "Launcher",
};

/* The files in a folder under the game folder. */
std::vector<std::string> ListFolder(const std::string& relative)
{
    struct Names {
        std::vector<std::string> files;
    } names;
    const std::string dir = std::string(game_folder_get()) + "/" + relative;
    SDL_EnumerateDirectory(
        dir.c_str(),
        [](void* user, const char*, const char* name) -> SDL_EnumerationResult {
            static_cast<Names*>(user)->files.push_back(name);
            return SDL_ENUM_CONTINUE;
        },
        &names);
    return names.files;
}

/* The art files for the entries: CampaignSelect<Name>.png (+H, +P). */
void FindArt(SDL_Renderer* r, std::vector<Entry>& entries)
{
    for (const char* folder : kArtFolders) {
        const std::vector<std::string> files = ListFolder(folder);
        std::map<std::string, std::string> stems; /* lower-case stem -> file name */
        for (const std::string& f : files) {
            std::string l = Lower(f);
            if (l.size() > 4 && l.compare(l.size() - 4, 4, ".png") == 0 && l.rfind("campaignselect", 0) == 0)
                stems[l.substr(0, l.size() - 4)] = f;
        }
        if (stems.empty()) continue;
        auto isBase = [&](const std::string& s) {
            const char last = s.back();
            return !((last == 'h' || last == 'p') && stems.count(s.substr(0, s.size() - 1)));
        };
        for (Entry& e : entries) {
            if (e.art[0]) continue;
            const std::string want = e.mod.empty() ? "classic" : Plain(e.mod);
            for (const auto& kv : stems) {
                if (!isBase(kv.first)) continue;
                const std::string b = kv.first.substr(strlen("campaignselect"));
                if (b.empty() || (want.find(b) == std::string::npos && b.find(want) == std::string::npos)) continue;
                const std::string stem = std::string(folder) + "/" + kv.second.substr(0, kv.second.size() - 4);
                e.art[0] = LoadTexture(r, stem + ".png");
                e.art[1] = LoadTexture(r, stem + "H.png");
                e.art[2] = LoadTexture(r, stem + "P.png");
                if (!e.art[1]) e.art[1] = e.art[0];
                if (!e.art[2]) e.art[2] = e.art[1];
                SDL_Log("Launcher: %s uses %s", e.label.c_str(), stem.c_str());
                break;
            }
        }
    }
}

int Hit(const std::vector<Entry>& entries, float x, float y)
{
    for (size_t i = 0; i < entries.size(); i++) {
        const SDL_FRect& r = entries[i].rect;
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return (int)i;
    }
    return -1;
}

/* The cards in a row under the logo, as large as the screen allows. */
void Layout(float w, float h, std::vector<Entry>& entries)
{
    const float aspect = 640.0f / 1080.0f;
    const float top = h * 0.36f, gap = w * 0.02f;
    float ch = h * 0.60f;
    float cw = ch * aspect;
    const float n = (float)entries.size();
    if (n * cw + (n - 1) * gap > w * 0.92f) {
        cw = (w * 0.92f - (n - 1) * gap) / n;
        ch = cw / aspect;
    }
    const float total = n * cw + (n - 1) * gap;
    for (size_t i = 0; i < entries.size(); i++)
        entries[i].rect = SDL_FRect{ (w - total) / 2 + (float)i * (cw + gap), top, cw, ch };
}

} // namespace

bool IOS_RunLauncher(const std::vector<std::string>& mods, const std::string& last, std::string* chosen)
{
    /* Closing this window is not quitting: the game opens its own next. */
    SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");

    SDL_Window* window = NULL;
    SDL_Renderer* renderer = NULL;
    if (!SDL_CreateWindowAndRenderer("LRR Portable", 0, 0, SDL_WINDOW_FULLSCREEN | SDL_WINDOW_HIGH_PIXEL_DENSITY,
                                     &window, &renderer)) {
        /* No launcher is better than no game: start the original. */
        SDL_Log("Launcher: could not open a window (%s); starting the original game", SDL_GetError());
        chosen->clear();
        return true;
    }
    SDL_Log("Launcher: %d mod(s) found", (int)mods.size());

    Courier courier;
    courier.Load(renderer);
    SDL_Texture* logo = NULL;
    for (const char* folder : kArtFolders) {
        if (!logo) logo = LoadTexture(renderer, std::string(folder) + "/logo.png", true);
    }
    std::vector<Entry> entries;
    for (size_t i = 0; i <= mods.size(); i++) {
        Entry e{};
        e.mod = i == 0 ? "" : mods[i - 1];
        e.label = i == 0 ? "Original game" : e.mod;
        e.last = e.mod == last;
        entries.push_back(e);
    }
    FindArt(renderer, entries);
    SDL_Log("Launcher: font %s, logo %s, art for %d of %d entries", courier.ok ? "Courier Prime" : "plain",
            logo ? "found" : "not found", (int)std::count_if(entries.begin(), entries.end(), [](const Entry& e) { return e.art[0] != NULL; }),
            (int)entries.size());

    bool result = false;
    int pressed = -1, hover = -1;
    bool done = false;
    while (!done) {
        int pw = 0, ph = 0;
        SDL_GetCurrentRenderOutputSize(renderer, &pw, &ph);
        const float w = (float)pw, h = (float)ph;
        Layout(w, h, entries);

        SDL_Event e;
        if (SDL_WaitEventTimeout(&e, 100)) {
            do {
                if (e.type == SDL_EVENT_QUIT) {
                    done = true;
                } else if (e.type == SDL_EVENT_MOUSE_MOTION || e.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                           e.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                    const float wx = e.type == SDL_EVENT_MOUSE_MOTION ? e.motion.x : e.button.x;
                    const float wy = e.type == SDL_EVENT_MOUSE_MOTION ? e.motion.y : e.button.y;
                    float rx = 0, ry = 0;
                    SDL_RenderCoordinatesFromWindow(renderer, wx, wy, &rx, &ry);
                    const int hit = Hit(entries, rx, ry);
                    if (e.type == SDL_EVENT_MOUSE_MOTION) {
                        hover = hit;
                    } else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                        pressed = hit;
                    } else {
                        if (hit >= 0 && hit == pressed) {
                            *chosen = entries[(size_t)hit].mod;
                            result = true;
                            done = true;
                        }
                        pressed = -1;
                    }
                }
            } while (!done && SDL_PollEvent(&e));
        }

        SDL_SetRenderDrawColor(renderer, 14, 11, 8, 255);
        SDL_RenderClear(renderer);

        /* The logo, then a line under it. */
        float logoBottom = h * 0.04f;
        if (logo) {
            float lw = 0, lh = 0;
            SDL_GetTextureSize(logo, &lw, &lh);
            const float height = std::min(h * 0.22f, w * 0.8f * lh / lw);
            const float width = height * lw / lh;
            SDL_FRect dst{ (w - width) / 2, h * 0.04f, width, height };
            SDL_RenderTexture(renderer, logo, NULL, &dst);
            logoBottom = dst.y + dst.h;
        } else {
            DrawText(renderer, courier, w / 2, h * 0.12f, h * 0.07f, "LEGO ROCK RAIDERS", 255, 170, 40);
            logoBottom = h * 0.2f;
        }
        DrawText(renderer, courier, w / 2, logoBottom + h * 0.04f, h * 0.035f, "Choose a version", 200, 200, 190);

        for (size_t i = 0; i < entries.size(); i++) {
            const Entry& en = entries[i];
            const int state = (int)i == pressed ? 2 : ((int)i == hover || en.last) ? 1 : 0;
            if (en.art[state]) {
                SDL_RenderTexture(renderer, en.art[state], NULL, &en.rect);
            } else {
                const bool down = state == 2;
                SDL_SetRenderDrawColor(renderer, down ? 120 : 52, down ? 78 : 40, down ? 20 : 26, 255);
                SDL_RenderFillRect(renderer, &en.rect);
                SDL_SetRenderDrawColor(renderer, state ? 255 : 150, state ? 170 : 110, state ? 40 : 50, 255);
                SDL_RenderRect(renderer, &en.rect);
                DrawText(renderer, courier, en.rect.x + en.rect.w / 2, en.rect.y + en.rect.h / 2,
                         std::min(en.rect.w / 12.0f, h * 0.05f), en.label, 235, 225, 205);
            }
        }
        SDL_RenderPresent(renderer);
    }

    for (Entry& en : entries) {
        for (int k = 2; k >= 0; k--) {
            if (en.art[k] && (k == 0 || en.art[k] != en.art[k - 1])) SDL_DestroyTexture(en.art[k]);
        }
    }
    if (logo) SDL_DestroyTexture(logo);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    /* A quit queued by the window going away is not the player's. */
    SDL_FlushEvents(SDL_EVENT_QUIT, SDL_EVENT_QUIT);
    return result;
}
