#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>

#include <SDL.h>
#include <SDL_gamecontroller.h>
#include <GoldHEN.h>

// Aether UI uses a 1280x720 logical canvas. SDL scales it to the actual
// fullscreen surface, so the same layout fills 720p and 1080p displays.
static constexpr int UI_W = 1280;
static constexpr int UI_H = 720;

static const char* APP_ROOT = "/data/Aether";
static const char* WALLPAPER_ROOT = "/data/Aether/wallpapers";
static const char* SETTINGS_FILE = "/data/Aether/settings.cfg";
static const char* STATUS_FILE = "/data/Aether/status.txt";

static const char* PRX_SOURCE = "/app0/Aether.prx";
static const char* PRX_DEST = "/data/GoldHEN/plugins/Aether.prx";

static const char* STORAGE_ROOTS[] = {
    "/mnt/usb0",
    "/mnt/usb1",
    "/data"
};
static constexpr int STORAGE_ROOT_COUNT = 3;

struct Settings {
    bool loop = true;
    bool hud = true;
    bool parallax = true;
    bool effects = true;
    int speed = 50;
    int brightness = 50;
    int contrast = 50;
    int saturation = 50;
    int selectedWallpaper = 0;
};

struct FileEntry {
    std::string name;
    std::string path;
    bool directory = false;
};

static Settings settings;
static SDL_Window* window = nullptr;
static SDL_Renderer* renderer = nullptr;
static SDL_Surface* windowSurface = nullptr;
static SDL_GameController* gameController = nullptr;
static SDL_Joystick* rawJoystick = nullptr;
static SDL_JoystickID joystickInstance = -1;
static bool usingGameController = false;
static bool controllerConnected = false;
static bool fullscreenActive = false;

static std::vector<FileEntry> entries;
static std::string currentDirectory = "/data";
static std::string importRoot = "/mnt/usb0";
static std::string selectedFile;
static std::string statusMessage = "AETHER READY";
static std::string controllerName = "NO CONTROLLER DETECTED";
static std::string lastInputMessage = "WAITING FOR INPUT";

static int selectedEntry = 0;
static int selectedMenu = 0;
static int storageIndex = 0;
static int connectedJoystickCount = 0;
static int rawAxisX = 0;
static int rawAxisY = 0;
static int lastRawButton = -1;
static float animatedSelectionY = 0.0f;
static Uint32 lastFrameTicks = 0;
static Uint32 lastAxisMoveTicks = 0;
static bool running = true;
static bool browserOpen = false;
static bool settingsOpen = false;

// ============================================================
// FILESYSTEM
// ============================================================

static bool pathExists(const std::string& path) {
    struct stat st {};
    return stat(path.c_str(), &st) == 0;
}

static bool isDirectory(const std::string& path) {
    struct stat st {};
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

static bool makeDirectory(const char* path) {
    if (mkdir(path, 0777) == 0) return true;
    return errno == EEXIST;
}

static bool ensureDirectories() {
    makeDirectory(APP_ROOT);
    makeDirectory(WALLPAPER_ROOT);
    makeDirectory("/data/GoldHEN");
    makeDirectory("/data/GoldHEN/plugins");
    return isDirectory(WALLPAPER_ROOT);
}

static std::string joinPath(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    if (a.back() == '/') return a + b;
    return a + "/" + b;
}

static std::string fileExtension(const std::string& name) {
    const size_t dot = name.find_last_of('.');
    if (dot == std::string::npos) return "";
    std::string ext = name.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return ext;
}

static bool supportedImage(const std::string& name) {
    const std::string ext = fileExtension(name);
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg";
}

static bool supportedWallpaper(const std::string& name) {
    const std::string ext = fileExtension(name);
    return supportedImage(name) || ext == ".mp4" || ext == ".webm";
}

// ============================================================
// FILE COPYING
// ============================================================

static bool copyFile(const std::string& source, const std::string& destination) {
    const int in = open(source.c_str(), O_RDONLY);
    if (in < 0) return false;

    const int out = open(destination.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (out < 0) {
        close(in);
        return false;
    }

    char buffer[16384];
    bool success = true;
    while (true) {
        const ssize_t bytesRead = read(in, buffer, sizeof(buffer));
        if (bytesRead == 0) break;
        if (bytesRead < 0) {
            if (errno == EINTR) continue;
            success = false;
            break;
        }

        ssize_t offset = 0;
        while (offset < bytesRead) {
            const ssize_t bytesWritten = write(
                out, buffer + offset, static_cast<size_t>(bytesRead - offset)
            );
            if (bytesWritten < 0) {
                if (errno == EINTR) continue;
                success = false;
                break;
            }
            if (bytesWritten == 0) {
                success = false;
                break;
            }
            offset += bytesWritten;
        }
        if (!success) break;
    }

    if (close(in) != 0) success = false;
    if (close(out) != 0) success = false;
    if (!success) unlink(destination.c_str());
    return success;
}

// ============================================================
// SETTINGS AND STATUS
// ============================================================

static void writeStatus(const std::string& message) {
    FILE* file = fopen(STATUS_FILE, "w");
    if (!file) return;
    fprintf(file, "%s\n", message.c_str());
    fclose(file);
}

static void setStatus(const std::string& message) {
    statusMessage = message;
    writeStatus(message);
}

static void saveSettings() {
    FILE* file = fopen(SETTINGS_FILE, "w");
    if (!file) {
        setStatus("SETTINGS SAVE FAILED");
        return;
    }

    fprintf(file, "%d %d %d %d %d %d %d %d %d\n",
        settings.loop ? 1 : 0,
        settings.hud ? 1 : 0,
        settings.parallax ? 1 : 0,
        settings.effects ? 1 : 0,
        settings.speed,
        settings.brightness,
        settings.contrast,
        settings.saturation,
        settings.selectedWallpaper);
    fclose(file);
    setStatus("SETTINGS SAVED");
}

static void loadSettings() {
    FILE* file = fopen(SETTINGS_FILE, "r");
    if (!file) return;

    int loopValue = 1, hudValue = 1, parallaxValue = 1, effectsValue = 1;
    int speedValue = 50, brightnessValue = 50, contrastValue = 50;
    int saturationValue = 50, wallpaperValue = 0;
    const int count = fscanf(file, "%d %d %d %d %d %d %d %d %d",
        &loopValue, &hudValue, &parallaxValue, &effectsValue,
        &speedValue, &brightnessValue, &contrastValue,
        &saturationValue, &wallpaperValue);
    fclose(file);

    if (count != 9) {
        statusMessage = "INVALID SETTINGS - USING DEFAULTS";
        return;
    }

    settings.loop = loopValue != 0;
    settings.hud = hudValue != 0;
    settings.parallax = parallaxValue != 0;
    settings.effects = effectsValue != 0;
    settings.speed = std::clamp(speedValue, 0, 100);
    settings.brightness = std::clamp(brightnessValue, 0, 100);
    settings.contrast = std::clamp(contrastValue, 0, 100);
    settings.saturation = std::clamp(saturationValue, 0, 100);
    settings.selectedWallpaper = std::max(0, wallpaperValue);
}

// ============================================================
// DIRECTORY BROWSER AND STORAGE
// ============================================================

static void refreshDirectory() {
    entries.clear();
    selectedEntry = 0;

    DIR* dir = opendir(currentDirectory.c_str());
    if (!dir) {
        setStatus("CANNOT OPEN DIRECTORY");
        return;
    }

    struct dirent* item;
    while ((item = readdir(dir)) != nullptr) {
        const std::string name = item->d_name;
        if (name == "." || name == "..") continue;

        const std::string fullPath = joinPath(currentDirectory, name);
        struct stat st {};
        if (stat(fullPath.c_str(), &st) != 0) continue;

        FileEntry entry;
        entry.name = name;
        entry.path = fullPath;
        entry.directory = S_ISDIR(st.st_mode);
        entries.push_back(entry);
    }
    closedir(dir);

    std::sort(entries.begin(), entries.end(), [](const FileEntry& a, const FileEntry& b) {
        if (a.directory != b.directory) return a.directory > b.directory;
        return a.name < b.name;
    });

    setStatus("BROWSING " + currentDirectory + " - " +
              std::to_string(entries.size()) + " ITEMS");
}

static void openSelectedEntry() {
    if (selectedEntry < 0 || selectedEntry >= static_cast<int>(entries.size())) return;
    const FileEntry& entry = entries[static_cast<size_t>(selectedEntry)];

    if (entry.directory) {
        currentDirectory = entry.path;
        refreshDirectory();
        return;
    }

    if (supportedWallpaper(entry.name)) {
        selectedFile = entry.path;
        setStatus("SELECTED: " + entry.name);
    } else {
        setStatus("UNSUPPORTED FILE TYPE");
    }
}

static void goToParentDirectory() {
    if (currentDirectory == "/") return;
    const size_t slash = currentDirectory.find_last_of('/');
    if (slash == std::string::npos || slash == 0) currentDirectory = "/";
    else currentDirectory.resize(slash);
    refreshDirectory();
}

static void cycleStorageRoot() {
    storageIndex = (storageIndex + 1) % STORAGE_ROOT_COUNT;
    importRoot = STORAGE_ROOTS[storageIndex];
    currentDirectory = importRoot;
    refreshDirectory();
    setStatus("STORAGE LOCATION: " + importRoot);
}

// ============================================================
// IMPORT AND GOLDHEN PRX
// ============================================================

static bool importSelectedWallpaper() {
    if (selectedFile.empty()) {
        setStatus("NO FILE SELECTED");
        return false;
    }

    const size_t slash = selectedFile.find_last_of('/');
    const std::string name = slash == std::string::npos
        ? selectedFile : selectedFile.substr(slash + 1);

    if (!supportedWallpaper(name)) {
        setStatus("UNSUPPORTED WALLPAPER FORMAT");
        return false;
    }
    if (!ensureDirectories()) {
        setStatus("WALLPAPER DIRECTORY UNAVAILABLE");
        return false;
    }

    const std::string destination = joinPath(WALLPAPER_ROOT, name);
    if (selectedFile == destination) {
        setStatus("FILE ALREADY IN LIBRARY");
        return false;
    }
    if (!copyFile(selectedFile, destination)) {
        setStatus("IMPORT FAILED - CHECK STORAGE");
        return false;
    }

    setStatus("IMPORTED: " + name);
    return true;
}

static bool installPlugin() {
    if (!pathExists(PRX_SOURCE)) {
        setStatus("AETHER.PRX NOT FOUND IN APP0");
        return false;
    }

    makeDirectory("/data/GoldHEN");
    makeDirectory("/data/GoldHEN/plugins");
    if (!copyFile(PRX_SOURCE, PRX_DEST)) {
        setStatus("PRX COPY FAILED");
        return false;
    }

    setStatus("AETHER PRX INSTALLED");
    return true;
}

static bool requestPluginLoad() {
    if (!pathExists(PRX_DEST)) {
        setStatus("PLUGIN NOT INSTALLED");
        return false;
    }

    char processName[] = "SceShellUI";
    char pluginPath[] = "/data/GoldHEN/plugins/Aether.prx";
    const int result = sys_sdk_proc_prx_load(processName, pluginPath);
    if (result < 0) {
        setStatus("GOLDHEN LOAD REQUEST FAILED: " + std::to_string(result));
        return false;
    }

    setStatus("GOLDHEN ACCEPTED PRX LOAD REQUEST: " + std::to_string(result));
    return true;
}

static void deployAndLoadPlugin() {
    if (installPlugin()) requestPluginLoad();
}

// ============================================================
// DRAWING PRIMITIVES
// ============================================================

static void setColor(Uint8 r, Uint8 g, Uint8 b, Uint8 a = 255) {
    SDL_SetRenderDrawColor(renderer, r, g, b, a);
}

static void fillRect(int x, int y, int w, int h,
                     Uint8 r, Uint8 g, Uint8 b, Uint8 a = 255) {
    if (!renderer || w <= 0 || h <= 0) return;
    setColor(r, g, b, a);
    SDL_Rect rect { x, y, w, h };
    SDL_RenderFillRect(renderer, &rect);
}

static void drawLine(int x1, int y1, int x2, int y2,
                     Uint8 r, Uint8 g, Uint8 b, Uint8 a = 255) {
    setColor(r, g, b, a);
    SDL_RenderDrawLine(renderer, x1, y1, x2, y2);
}

static int integerSqrt(int value) {
    if (value <= 0) return 0;
    int x = value;
    int next = (x + 1) / 2;
    while (next < x) {
        x = next;
        next = (x + value / x) / 2;
    }
    return x;
}

static void drawRoundFill(int x, int y, int w, int h, int radius,
                          Uint8 r, Uint8 g, Uint8 b, Uint8 a = 255) {
    if (w <= 0 || h <= 0) return;
    radius = std::max(0, std::min(radius, std::min(w, h) / 2));
    if (radius == 0) {
        fillRect(x, y, w, h, r, g, b, a);
        return;
    }

    // Fill the central body in two rectangles, then draw only the curved rows.
    // This avoids hundreds of SDL calls for each large translucent panel.
    fillRect(x + radius, y, w - radius * 2, h, r, g, b, a);
    fillRect(x, y + radius, w, h - radius * 2, r, g, b, a);

    for (int row = 0; row < radius; ++row) {
        const int dy = radius - row - 1;
        const int inset = radius - integerSqrt(std::max(0, radius * radius - dy * dy));
        fillRect(x + inset, y + row, w - inset * 2, 1, r, g, b, a);
        fillRect(x + inset, y + h - row - 1, w - inset * 2, 1, r, g, b, a);
    }
}

static void drawRoundOutline(int x, int y, int w, int h, int radius,
                             Uint8 r, Uint8 g, Uint8 b, Uint8 a = 255) {
    if (w <= 0 || h <= 0) return;
    radius = std::max(0, std::min(radius, std::min(w, h) / 2));
    // A restrained rectangular stroke is cheaper than a per-pixel rounded path;
    // the translucent rounded fill and inset highlight carry the glass effect.
    setColor(r, g, b, a);
    SDL_Rect outline { x, y, w, h };
    SDL_RenderDrawRect(renderer, &outline);
}

static void glassPanel(int x, int y, int w, int h, bool highlighted = false) {
    // Layered translucent fills create a glass-like surface without textures.
    drawRoundFill(x + 3, y + 5, w, h, 18, 0, 0, 0, 75);
    drawRoundFill(x, y, w, h, 18, 18, 19, 22, 205);
    drawRoundFill(x + 2, y + 2, w - 4, h - 4, 16, 27, 28, 32, 90);
    drawRoundOutline(x, y, w, h, 18,
        highlighted ? 235 : 115,
        highlighted ? 235 : 118,
        highlighted ? 235 : 125,
        highlighted ? 125 : 75);
    drawLine(x + 24, y + 2, x + w - 24, y + 2,
        245, 245, 245, highlighted ? 75 : 35);
    if (highlighted) {
        fillRect(x + 18, y + 18, 3, h - 36, 245, 245, 245, 115);
    }
}

static void drawGlowRing(int cx, int cy, int radius, Uint8 alpha) {
    // Lightweight octagonal rings avoid a math-library dependency on PS4.
    const int diagonal = (radius * 7) / 10;
    const int px[8] = {
        cx, cx + diagonal, cx + radius, cx + diagonal,
        cx, cx - diagonal, cx - radius, cx - diagonal
    };
    const int py[8] = {
        cy - radius, cy - diagonal, cy, cy + diagonal,
        cy + radius, cy + diagonal, cy, cy - diagonal
    };
    for (int i = 0; i < 8; ++i) {
        const int next = (i + 1) % 8;
        drawLine(px[i], py[i], px[next], py[next], 230, 232, 235, alpha);
    }
}

// 5x7 bitmap alphabet. Each byte is one vertical column, low seven bits top-down.
static const uint8_t FONT_5X7[36][5] = {
    {0x7E,0x11,0x11,0x11,0x7E}, {0x7F,0x49,0x49,0x49,0x36},
    {0x3E,0x41,0x41,0x41,0x22}, {0x7F,0x41,0x41,0x22,0x1C},
    {0x7F,0x49,0x49,0x49,0x41}, {0x7F,0x09,0x09,0x09,0x01},
    {0x3E,0x41,0x49,0x49,0x7A}, {0x7F,0x08,0x08,0x08,0x7F},
    {0x00,0x41,0x7F,0x41,0x00}, {0x20,0x40,0x41,0x3F,0x01},
    {0x7F,0x08,0x14,0x22,0x41}, {0x7F,0x40,0x40,0x40,0x40},
    {0x7F,0x02,0x0C,0x02,0x7F}, {0x7F,0x04,0x08,0x10,0x7F},
    {0x3E,0x41,0x41,0x41,0x3E}, {0x7F,0x09,0x09,0x09,0x06},
    {0x3E,0x41,0x51,0x21,0x5E}, {0x7F,0x09,0x19,0x29,0x46},
    {0x46,0x49,0x49,0x49,0x31}, {0x01,0x01,0x7F,0x01,0x01},
    {0x3F,0x40,0x40,0x40,0x3F}, {0x1F,0x20,0x40,0x20,0x1F},
    {0x3F,0x40,0x38,0x40,0x3F}, {0x63,0x14,0x08,0x14,0x63},
    {0x07,0x08,0x70,0x08,0x07}, {0x61,0x51,0x49,0x45,0x43},
    {0x3E,0x45,0x49,0x51,0x3E}, {0x00,0x42,0x7F,0x40,0x00},
    {0x42,0x61,0x51,0x49,0x46}, {0x21,0x41,0x45,0x4B,0x31},
    {0x18,0x14,0x12,0x7F,0x10}, {0x27,0x45,0x45,0x45,0x39},
    {0x3C,0x4A,0x49,0x49,0x30}, {0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36}, {0x06,0x49,0x49,0x29,0x1E}
};

static void getGlyph(char c, uint8_t glyph[5]) {
    memset(glyph, 0, 5);
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    if (c >= 'A' && c <= 'Z') {
        memcpy(glyph, FONT_5X7[c - 'A'], 5);
        return;
    }
    if (c >= '0' && c <= '9') {
        memcpy(glyph, FONT_5X7[26 + c - '0'], 5);
        return;
    }

    switch (c) {
        case '.': glyph[3] = 0x60; glyph[4] = 0x60; break;
        case ',': glyph[3] = 0x60; glyph[4] = 0x20; break;
        case ':': glyph[2] = 0x36; break;
        case ';': glyph[2] = 0x36; glyph[3] = 0x20; break;
        case '-': glyph[1] = 0x08; glyph[2] = 0x08; glyph[3] = 0x08; break;
        case '_': glyph[0] = 0x40; glyph[1] = 0x40; glyph[2] = 0x40; glyph[3] = 0x40; glyph[4] = 0x40; break;
        case '/': glyph[0] = 0x60; glyph[1] = 0x18; glyph[2] = 0x06; glyph[3] = 0x01; break;
        case '\\': glyph[1] = 0x01; glyph[2] = 0x06; glyph[3] = 0x18; glyph[4] = 0x60; break;
        case '[': glyph[1] = 0x7F; glyph[2] = 0x41; glyph[3] = 0x41; break;
        case ']': glyph[1] = 0x41; glyph[2] = 0x41; glyph[3] = 0x7F; break;
        case '(': glyph[2] = 0x3E; glyph[3] = 0x41; break;
        case ')': glyph[1] = 0x41; glyph[2] = 0x3E; break;
        case '+': glyph[2] = 0x1C; glyph[1] = 0x08; glyph[3] = 0x08; break;
        case '=': glyph[1] = 0x14; glyph[2] = 0x14; glyph[3] = 0x14; break;
        case '%': glyph[0] = 0x63; glyph[1] = 0x13; glyph[2] = 0x08; glyph[3] = 0x64; glyph[4] = 0x63; break;
        case '!': glyph[2] = 0x5F; glyph[3] = 0x5F; break;
        case '?': glyph[0] = 0x02; glyph[1] = 0x01; glyph[2] = 0x59; glyph[3] = 0x09; glyph[4] = 0x06; break;
        case '#': glyph[0] = 0x14; glyph[1] = 0x7F; glyph[2] = 0x14; glyph[3] = 0x7F; glyph[4] = 0x14; break;
        case '>': glyph[0] = 0x41; glyph[1] = 0x22; glyph[2] = 0x14; glyph[3] = 0x08; break;
        case '<': glyph[1] = 0x08; glyph[2] = 0x14; glyph[3] = 0x22; glyph[4] = 0x41; break;
        case '|': glyph[2] = 0x7F; break;
        case '\'': glyph[2] = 0x03; glyph[3] = 0x01; break;
        default: break;
    }
}

static void drawText(int x, int y, const std::string& value,
                     Uint8 r = 225, Uint8 g = 226, Uint8 b = 230,
                     Uint8 a = 255, int scale = 2, int maxChars = 120) {
    if (scale < 1) scale = 1;
    const int limit = std::min(static_cast<int>(value.size()), maxChars);
    int cursorX = x;
    for (int i = 0; i < limit; ++i) {
        uint8_t glyph[5];
        getGlyph(value[static_cast<size_t>(i)], glyph);
        // Merge adjacent lit pixels into horizontal spans. This keeps the
        // bitmap font crisp while reducing renderer calls substantially.
        for (int row = 0; row < 7; ++row) {
            int col = 0;
            while (col < 5) {
                while (col < 5 && (glyph[col] & (1u << row)) == 0) ++col;
                if (col >= 5) break;
                const int spanStart = col;
                while (col < 5 && (glyph[col] & (1u << row)) != 0) ++col;
                fillRect(cursorX + spanStart * scale, y + row * scale,
                    (col - spanStart) * scale, scale, r, g, b, a);
            }
        }
        cursorX += 7 * scale;
    }
}

static std::string fitText(const std::string& value, size_t maxChars) {
    if (value.size() <= maxChars) return value;
    if (maxChars <= 3) return value.substr(0, maxChars);
    return value.substr(0, maxChars - 3) + "...";
}

static void drawPill(int x, int y, int w, const std::string& label,
                     bool active = false) {
    drawRoundFill(x, y, w, 28, 14,
        active ? 238 : 55, active ? 239 : 57, active ? 242 : 61,
        active ? 35 : 80);
    drawRoundOutline(x, y, w, 28, 14, 190, 192, 198, active ? 130 : 75);
    drawText(x + 12, y + 9, label,
        active ? 250 : 165, active ? 250 : 168, active ? 250 : 175,
        255, 1, 36);
}

// ============================================================
// UI LAYOUT
// ============================================================

static void drawBackdrop(Uint32 ticks) {
    fillRect(0, 0, UI_W, UI_H, 7, 8, 10, 255);

    // Subtle monochrome atmosphere and a low-contrast technical grid.
    fillRect(0, 0, UI_W, 2, 235, 236, 240, 80);
    fillRect(0, 0, 245, UI_H, 12, 13, 16, 220);
    for (int x = 280; x < UI_W; x += 80)
        drawLine(x, 0, x, UI_H, 150, 153, 160, 9);
    for (int y = 40; y < UI_H; y += 80)
        drawLine(245, y, UI_W, y, 150, 153, 160, 8);

    const int pulse = static_cast<int>((ticks / 22) % 40);
    drawGlowRing(1115, 112, 165 + pulse / 3, 10);
    drawGlowRing(1115, 112, 205 + pulse / 4, 7);
    drawLine(270, 94, 1245, 94, 235, 236, 240, 28);
}

static void drawBrandMark(int x, int y) {
    drawLine(x, y + 30, x + 21, y - 8, 240, 241, 244, 235);
    drawLine(x + 21, y - 8, x + 42, y + 30, 240, 241, 244, 235);
    drawLine(x + 9, y + 13, x + 33, y + 13, 240, 241, 244, 150);
    drawLine(x + 5, y + 23, x + 37, y + 23, 240, 241, 244, 65);
}

static void drawSidebar() {
    fillRect(0, 0, 246, UI_H, 12, 13, 16, 245);
    fillRect(244, 0, 2, UI_H, 220, 222, 228, 25);

    drawBrandMark(30, 51);
    drawText(86, 27, "AETHER", 247, 247, 249, 255, 3, 20);
    drawText(87, 57, "WALLPAPER SYSTEM", 137, 139, 145, 255, 1, 22);
    drawLine(24, 99, 220, 99, 215, 218, 224, 45);
    drawText(28, 124, "WORKSPACE", 113, 116, 123, 255, 1, 24);

    const char* labels[6] = {
        "BROWSE LIBRARY",
        "IMPORT MEDIA",
        "PREFERENCES",
        "INSTALL PLUGIN",
        "SAVE SETTINGS",
        "EXIT AETHER"
    };
    const char* numbers[6] = { "01", "02", "03", "04", "05", "06" };

    for (int i = 0; i < 6; ++i) {
        const int y = 158 + i * 66;
        bool active = false;
        if (!browserOpen && !settingsOpen) {
            active = selectedMenu == i;
        } else if (browserOpen) {
            const bool inLibrary = currentDirectory == WALLPAPER_ROOT ||
                currentDirectory.rfind(std::string(WALLPAPER_ROOT) + "/", 0) == 0;
            active = (i == (inLibrary ? 0 : 1));
        }
        if (active) {
            drawRoundFill(16, y - 11, 212, 48, 12, 235, 236, 240, 22);
            drawRoundOutline(16, y - 11, 212, 48, 12, 235, 236, 240, 75);
            fillRect(17, y - 1, 3, 27, 245, 246, 248, 215);
        }
        drawText(31, y + 3, numbers[i],
            active ? 245 : 92, active ? 245 : 96, active ? 248 : 103,
            255, 1, 3);
        drawText(67, y, labels[i],
            active ? 250 : 151, active ? 250 : 154, active ? 253 : 162,
            255, 1, 24);
    }

    drawLine(24, 575, 220, 575, 215, 218, 224, 38);
    drawText(28, 598, "SYSTEM", 118, 121, 128, 255, 1, 20);
    drawPill(28, 620, 114, controllerConnected ? "PAD READY" : "NO PAD", controllerConnected);
    drawText(28, 668, "AETH00001", 100, 103, 111, 255, 1, 20);
}

static void drawTopBar(const std::string& section) {
    drawText(280, 31, section, 239, 240, 243, 255, 2, 48);
    drawText(280, 61, "CONTROL CENTER  /  PLAYSTATION 4", 116, 119, 126, 255, 1, 54);
    drawRoundFill(1064, 27, 178, 39, 18, 255, 255, 255, 9);
    drawRoundOutline(1064, 27, 178, 39, 18, 200, 202, 208, 50);
    fillRect(1080, 42, 7, 7,
        controllerConnected ? 225 : 125,
        controllerConnected ? 226 : 128,
        controllerConnected ? 230 : 133, 255);
    drawText(1098, 40, controllerConnected ? "CONTROLLER OK" : "CONTROLLER OFF",
        170, 173, 180, 255, 1, 24);
}

static void drawFooter() {
    drawLine(270, 674, 1245, 674, 215, 218, 224, 36);
    drawText(280, 691, "X  SELECT", 179, 181, 187, 255, 1, 18);
    drawText(415, 691, "O  BACK", 179, 181, 187, 255, 1, 18);
    drawText(540, 691, "TRIANGLE  IMPORT", 179, 181, 187, 255, 1, 26);
    drawText(742, 691, "SQUARE  STORAGE", 179, 181, 187, 255, 1, 26);
    drawText(1080, 691, "AETHER  /  01", 112, 115, 122, 255, 1, 22);
}

static void drawHome(Uint32 ticks) {
    drawTopBar("OVERVIEW");

    glassPanel(278, 105, 650, 270, true);
    drawText(313, 135, "PERSONAL WALLPAPER ENVIRONMENT", 151, 154, 161, 255, 1, 48);
    drawText(313, 180, "YOUR MEDIA.", 249, 249, 250, 255, 4, 28);
    drawText(313, 224, "YOUR SPACE.", 249, 249, 250, 255, 4, 28);
    drawText(315, 289, "MANAGE WALLPAPERS AND STORAGE FROM ONE PLACE.",
        166, 169, 176, 255, 1, 58);
    drawPill(315, 324, 150, "LOCAL LIBRARY", true);
    drawPill(477, 324, 144, "USB STORAGE", false);

    // Minimal animated orbit emblem. Motion stays subtle and inexpensive.
    const int orbitPhase = static_cast<int>((ticks / 32) % 80);
    int orbitX = 795;
    int orbitY = 238;
    if (orbitPhase < 20) {
        orbitX += (13 * orbitPhase) / 20;
        orbitY += (-13 * (20 - orbitPhase)) / 20;
    } else if (orbitPhase < 40) {
        const int p = orbitPhase - 20;
        orbitX += (13 * (20 - p)) / 20;
        orbitY += (13 * p) / 20;
    } else if (orbitPhase < 60) {
        const int p = orbitPhase - 40;
        orbitX -= (13 * p) / 20;
        orbitY += (13 * (20 - p)) / 20;
    } else {
        const int p = orbitPhase - 60;
        orbitX -= (13 * (20 - p)) / 20;
        orbitY -= (13 * p) / 20;
    }
    drawGlowRing(795, 238, 76, 45);
    drawGlowRing(795, 238, 61, 28);
    drawGlowRing(orbitX, orbitY, 5, 190);
    drawLine(795, 170, 795, 306, 220, 222, 229, 32);
    drawLine(727, 238, 863, 238, 220, 222, 229, 32);
    drawText(779, 222, "A", 250, 250, 252, 255, 4, 2);

    glassPanel(950, 105, 292, 270, false);
    drawText(978, 133, "SYSTEM STATUS", 222, 224, 229, 255, 1, 28);
    drawLine(977, 160, 1214, 160, 210, 213, 220, 45);
    drawText(978, 184, "CONTROLLER", 118, 121, 128, 255, 1, 22);
    drawText(978, 207, controllerConnected ? "CONNECTED" : "NOT DETECTED",
        controllerConnected ? 230 : 178,
        controllerConnected ? 232 : 180,
        controllerConnected ? 236 : 185, 255, 2, 24);
    drawText(978, 250, "LIBRARY", 118, 121, 128, 255, 1, 22);
    drawText(978, 273, isDirectory(WALLPAPER_ROOT) ? "AVAILABLE" : "NOT FOUND",
        218, 220, 225, 255, 2, 24);
    drawText(978, 318, "PLUGIN FILE", 118, 121, 128, 255, 1, 22);
    drawText(978, 341, pathExists(PRX_DEST) ? "INSTALLED" : "NOT INSTALLED",
        195, 198, 204, 255, 1, 26);

    glassPanel(278, 398, 300, 235, false);
    glassPanel(596, 398, 314, 235, false);
    glassPanel(928, 398, 314, 235, false);

    drawText(307, 430, "01  LIBRARY", 151, 154, 161, 255, 1, 30);
    drawText(307, 473, "BROWSE", 245, 246, 248, 255, 3, 20);
    drawText(307, 513, "YOUR WALLPAPER FILES", 145, 148, 155, 255, 1, 29);
    drawText(307, 584, "OPEN WITH X", 205, 207, 212, 255, 1, 22);

    drawText(625, 430, "02  IMPORT", 151, 154, 161, 255, 1, 30);
    drawText(625, 473, "ADD MEDIA", 245, 246, 248, 255, 3, 22);
    drawText(625, 513, "FROM CONNECTED STORAGE", 145, 148, 155, 255, 1, 30);
    drawText(625, 584, "SELECT USB ROOT", 205, 207, 212, 255, 1, 24);

    drawText(957, 430, "03  PREFERENCES", 151, 154, 161, 255, 1, 34);
    drawText(957, 473, "TUNE AETHER", 245, 246, 248, 255, 3, 24);
    drawText(957, 513, "SAVE YOUR CONFIGURATION", 145, 148, 155, 255, 1, 34);
    drawText(957, 584, "CUSTOMIZE SETTINGS", 205, 207, 212, 255, 1, 27);

    // A very fine moving highlight gives the large panel a living surface.
    const int sweepX = 280 + static_cast<int>((ticks % 7000) * 640ULL / 7000ULL);
    fillRect(sweepX, 106, 2, 2, 255, 255, 255, 55);
}

static void drawFileIcon(int x, int y, bool directory, bool selected) {
    const Uint8 bright = selected ? 245 : 143;
    drawRoundFill(x, y, 22, 25, 4,
        directory ? 200 : 105, directory ? 202 : 108,
        directory ? 207 : 114, selected ? 45 : 25);
    drawRoundOutline(x, y, 22, 25, 4, bright, bright, bright, selected ? 190 : 80);
    if (directory) {
        fillRect(x + 3, y + 6, 16, 2, bright, bright, bright, selected ? 210 : 110);
        fillRect(x + 3, y + 11, 13, 2, bright, bright, bright, selected ? 210 : 110);
    } else {
        fillRect(x + 5, y + 6, 12, 1, bright, bright, bright, selected ? 210 : 110);
        fillRect(x + 5, y + 11, 12, 1, bright, bright, bright, selected ? 210 : 110);
        fillRect(x + 5, y + 16, 8, 1, bright, bright, bright, selected ? 210 : 110);
    }
}

static void drawBrowser(Uint32 ticks) {
    drawTopBar("FILE EXPLORER");
    glassPanel(278, 105, 652, 538, false);
    glassPanel(950, 105, 292, 538, false);

    drawText(307, 132, "CURRENT LOCATION", 140, 143, 150, 255, 1, 30);
    drawText(307, 158, fitText(currentDirectory, 83), 235, 236, 240, 255, 1, 86);
    drawLine(304, 184, 904, 184, 210, 213, 220, 42);
    drawText(307, 198, "NAME", 116, 119, 126, 255, 1, 12);
    drawText(795, 198, "TYPE", 116, 119, 126, 255, 1, 12);

    const int visibleRows = 11;
    int start = std::max(0, selectedEntry - visibleRows + 1);
    if (selectedEntry < start) start = selectedEntry;
    const int rowHeight = 36;
    const int rowBase = 224;
    const int targetY = rowBase + (selectedEntry - start) * rowHeight - 3;
    if (animatedSelectionY == 0.0f) animatedSelectionY = static_cast<float>(targetY);
    animatedSelectionY += (static_cast<float>(targetY) - animatedSelectionY) * 0.24f;

    if (!entries.empty()) {
        drawRoundFill(296, static_cast<int>(animatedSelectionY), 610, 32, 8,
            235, 237, 241, 22);
        drawRoundOutline(296, static_cast<int>(animatedSelectionY), 610, 32, 8,
            235, 237, 241, 75);
    }

    for (int row = 0; row < visibleRows; ++row) {
        const int index = start + row;
        if (index >= static_cast<int>(entries.size())) break;
        const FileEntry& entry = entries[static_cast<size_t>(index)];
        const bool selected = index == selectedEntry;
        const int y = rowBase + row * rowHeight;
        drawFileIcon(310, y + 1, entry.directory, selected);
        drawText(345, y + 7, fitText(entry.name, 58),
            selected ? 250 : 162,
            selected ? 251 : 165,
            selected ? 253 : 172, 255, 1, 60);
        drawText(798, y + 8, entry.directory ? "FOLDER" : "FILE",
            selected ? 224 : 112,
            selected ? 226 : 115,
            selected ? 231 : 122, 255, 1, 12);
    }

    if (entries.empty()) {
        drawText(330, 300, "THIS FOLDER IS EMPTY", 200, 202, 208, 255, 2, 34);
        drawText(330, 333, "CONNECT STORAGE OR CHOOSE ANOTHER LOCATION",
            130, 133, 140, 255, 1, 53);
    }

    drawText(978, 134, "FILE DETAILS", 222, 224, 229, 255, 1, 27);
    drawLine(977, 160, 1214, 160, 210, 213, 220, 45);
    drawText(978, 184, "STORAGE ROOT", 116, 119, 126, 255, 1, 23);
    drawText(978, 207, fitText(importRoot, 32), 220, 222, 228, 255, 1, 34);
    drawText(978, 254, "SELECTED ITEM", 116, 119, 126, 255, 1, 23);

    std::string selectedName = "NONE";
    std::string selectedType = "-";
    if (selectedEntry >= 0 && selectedEntry < static_cast<int>(entries.size())) {
        const FileEntry& entry = entries[static_cast<size_t>(selectedEntry)];
        selectedName = fitText(entry.name, 32);
        selectedType = entry.directory ? "FOLDER" :
            (supportedWallpaper(entry.name) ? "SUPPORTED MEDIA" : "OTHER FILE");
    }
    drawText(978, 279, selectedName, 215, 217, 223, 255, 1, 34);
    drawText(978, 303, selectedType, 145, 148, 155, 255, 1, 34);

    drawLine(977, 340, 1214, 340, 210, 213, 220, 40);
    drawText(978, 363, "FORMATS", 116, 119, 126, 255, 1, 20);
    drawPill(978, 389, 63, "PNG");
    drawPill(1048, 389, 63, "JPG");
    drawPill(1118, 389, 82, "MP4 / WEBM");
    drawText(978, 445, "CONTROLS", 116, 119, 126, 255, 1, 20);
    drawText(978, 474, "UP / DOWN  MOVE", 184, 186, 192, 255, 1, 27);
    drawText(978, 499, "X  OPEN / SELECT", 184, 186, 192, 255, 1, 27);
    drawText(978, 524, "O  PARENT FOLDER", 184, 186, 192, 255, 1, 27);
    drawText(978, 549, "TRIANGLE  IMPORT", 184, 186, 192, 255, 1, 27);
    drawText(978, 596, "ITEMS: " + std::to_string(entries.size()),
        134, 137, 144, 255, 1, 24);

    const int pulse = static_cast<int>((ticks / 16) % 20);
    fillRect(304, 622, 80 + pulse, 2, 240, 241, 244, 45);
}

static void drawSettingSlider(int x, int y, int value, bool selected) {
    drawRoundFill(x, y, 160, 8, 4, 72, 74, 80, 130);
    drawRoundFill(x, y, (160 * value) / 100, 8, 4,
        selected ? 242 : 190, selected ? 243 : 192, selected ? 246 : 198, 200);
    const int knobX = x + (160 * value) / 100;
    drawRoundFill(knobX - 6, y - 5, 12, 18, 6,
        242, 243, 246, selected ? 245 : 150);
}

static void drawSettings() {
    drawTopBar("PREFERENCES");

    const char* labels[8] = {
        "LOOP PLAYBACK", "HUD OVERLAY", "GYRO PARALLAX", "VISUAL EFFECTS",
        "ANIMATION SPEED", "BRIGHTNESS", "CONTRAST", "SATURATION"
    };
    const bool boolValues[4] = {
        settings.loop, settings.hud, settings.parallax, settings.effects
    };
    const int numericValues[4] = {
        settings.speed, settings.brightness, settings.contrast, settings.saturation
    };

    for (int i = 0; i < 8; ++i) {
        const int col = i % 2;
        const int row = i / 2;
        const int x = 278 + col * 334;
        const int y = 112 + row * 130;
        const bool active = selectedMenu == i;
        glassPanel(x, y, 316, 112, active);
        drawText(x + 26, y + 22, labels[i],
            active ? 242 : 157, active ? 243 : 160, active ? 246 : 167,
            255, 1, 36);

        if (i < 4) {
            const bool on = boolValues[i];
            drawRoundFill(x + 26, y + 58, 76, 30, 15,
                on ? 225 : 65, on ? 227 : 67, on ? 232 : 72, on ? 34 : 100);
            drawRoundOutline(x + 26, y + 58, 76, 30, 15,
                on ? 225 : 150, on ? 227 : 152, on ? 232 : 158, 120);
            drawText(x + 39, y + 68, on ? "ON" : "OFF",
                on ? 245 : 157, on ? 246 : 160, on ? 249 : 166, 255, 1, 6);
        } else {
            drawSettingSlider(x + 125, y + 72, numericValues[i - 4], active);
            drawText(x + 26, y + 63, std::to_string(numericValues[i - 4]) + "%",
                active ? 248 : 185, active ? 249 : 188, active ? 252 : 195,
                255, 2, 8);
        }
    }

    glassPanel(950, 112, 292, 514, false);
    drawText(978, 142, "CONTROL GUIDE", 222, 224, 229, 255, 1, 28);
    drawLine(977, 168, 1214, 168, 210, 213, 220, 45);
    drawText(978, 198, "UP / DOWN", 238, 239, 243, 255, 1, 20);
    drawText(978, 220, "CHOOSE OPTION", 132, 135, 142, 255, 1, 27);
    drawText(978, 270, "LEFT / RIGHT", 238, 239, 243, 255, 1, 20);
    drawText(978, 292, "ADJUST VALUE", 132, 135, 142, 255, 1, 27);
    drawText(978, 342, "X", 238, 239, 243, 255, 2, 4);
    drawText(1004, 346, "SAVE SETTINGS", 132, 135, 142, 255, 1, 26);
    drawText(978, 394, "O", 238, 239, 243, 255, 2, 4);
    drawText(1004, 398, "RETURN", 132, 135, 142, 255, 1, 20);
    drawLine(977, 442, 1214, 442, 210, 213, 220, 40);
    drawText(978, 470, "CONTROLLER", 116, 119, 126, 255, 1, 22);
    drawText(978, 495, controllerConnected ? "CONNECTED" : "NOT DETECTED",
        controllerConnected ? 226 : 175,
        controllerConnected ? 228 : 178,
        controllerConnected ? 232 : 183, 255, 1, 26);
    drawText(978, 535, fitText(controllerName, 33), 137, 140, 147, 255, 1, 34);
    drawText(978, 584, "INPUT: " + fitText(lastInputMessage, 19),
        115, 118, 125, 255, 1, 34);
}

static void drawInterface() {
    if (!renderer || !window) return;
    const Uint32 ticks = SDL_GetTicks();
    drawBackdrop(ticks);
    drawSidebar();

    if (browserOpen) drawBrowser(ticks);
    else if (settingsOpen) drawSettings();
    else drawHome(ticks);

    if (settings.hud) {
        const std::string status = fitText(statusMessage, 92);
        drawText(280, 651, status, 128, 131, 138, 255, 1, 96);
    }

    drawFooter();
    // Keep the SDL window-surface update route used by the working build.
    SDL_UpdateWindowSurface(window);
}

// ============================================================
// SETTINGS INPUT AND UI ACTIONS
// ============================================================

static void changeSetting(int direction) {
    switch (selectedMenu) {
        case 0: settings.loop = !settings.loop; break;
        case 1: settings.hud = !settings.hud; break;
        case 2: settings.parallax = !settings.parallax; break;
        case 3: settings.effects = !settings.effects; break;
        case 4: settings.speed = std::clamp(settings.speed + direction * 5, 0, 100); break;
        case 5: settings.brightness = std::clamp(settings.brightness + direction * 5, 0, 100); break;
        case 6: settings.contrast = std::clamp(settings.contrast + direction * 5, 0, 100); break;
        case 7: settings.saturation = std::clamp(settings.saturation + direction * 5, 0, 100); break;
        default: break;
    }
    setStatus("SETTING UPDATED");
}

static void openLibrary() {
    browserOpen = true;
    settingsOpen = false;
    currentDirectory = WALLPAPER_ROOT;
    animatedSelectionY = 0.0f;
    refreshDirectory();
}

static void openImportBrowser() {
    browserOpen = true;
    settingsOpen = false;
    currentDirectory = importRoot;
    animatedSelectionY = 0.0f;
    refreshDirectory();
}

static void activateHomeSelection() {
    switch (selectedMenu) {
        case 0: openLibrary(); break;
        case 1: openImportBrowser(); break;
        case 2:
            settingsOpen = true;
            browserOpen = false;
            selectedMenu = 0;
            break;
        case 3: deployAndLoadPlugin(); break;
        case 4: saveSettings(); break;
        case 5: running = false; break;
        default: break;
    }
}

static void goBack() {
    if (settingsOpen) {
        settingsOpen = false;
        selectedMenu = 0;
    } else if (browserOpen) {
        if (currentDirectory == WALLPAPER_ROOT || currentDirectory == importRoot) {
            browserOpen = false;
        } else {
            goToParentDirectory();
        }
    } else {
        running = false;
    }
}

// SDL_GameController uses semantic button names and is preferred when mapped.
static void handleControllerButton(SDL_GameControllerButton button) {
    if (settingsOpen) {
        switch (button) {
            case SDL_CONTROLLER_BUTTON_DPAD_UP: selectedMenu = std::max(0, selectedMenu - 1); break;
            case SDL_CONTROLLER_BUTTON_DPAD_DOWN: selectedMenu = std::min(7, selectedMenu + 1); break;
            case SDL_CONTROLLER_BUTTON_DPAD_LEFT: changeSetting(-1); break;
            case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: changeSetting(1); break;
            case SDL_CONTROLLER_BUTTON_A: changeSetting(1); break;
            case SDL_CONTROLLER_BUTTON_B: goBack(); break;
            case SDL_CONTROLLER_BUTTON_X: saveSettings(); break;
            default: break;
        }
        return;
    }

    if (browserOpen) {
        switch (button) {
            case SDL_CONTROLLER_BUTTON_DPAD_UP:
                selectedEntry = std::max(0, selectedEntry - 1);
                break;
            case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
                if (!entries.empty())
                    selectedEntry = std::min(static_cast<int>(entries.size()) - 1, selectedEntry + 1);
                break;
            case SDL_CONTROLLER_BUTTON_A: openSelectedEntry(); break;
            case SDL_CONTROLLER_BUTTON_B:
                if (currentDirectory == WALLPAPER_ROOT || currentDirectory == importRoot)
                    browserOpen = false;
                else goToParentDirectory();
                break;
            case SDL_CONTROLLER_BUTTON_Y: importSelectedWallpaper(); break;
            case SDL_CONTROLLER_BUTTON_X: cycleStorageRoot(); break;
            case SDL_CONTROLLER_BUTTON_START: browserOpen = false; break;
            default: break;
        }
        return;
    }

    switch (button) {
        case SDL_CONTROLLER_BUTTON_DPAD_UP: selectedMenu = std::max(0, selectedMenu - 1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: selectedMenu = std::min(5, selectedMenu + 1); break;
        case SDL_CONTROLLER_BUTTON_A: activateHomeSelection(); break;
        case SDL_CONTROLLER_BUTTON_X: cycleStorageRoot(); break;
        case SDL_CONTROLLER_BUTTON_B: running = false; break;
        default: break;
    }
}

// Raw joystick fallback for controllers SDL does not have a GameController map for.
// Standard DualShock 4 HID button order: Square, Cross, Circle, Triangle, L1, R1,
// L2, R2, Share, Options, L3, R3, PS, Touchpad. Mapped SDL pads use the semantic
// GameController path above instead, avoiding double-triggered button actions.
static void handleRawJoystickButton(Uint8 button) {
    lastRawButton = static_cast<int>(button);
    lastInputMessage = "RAW BUTTON " + std::to_string(button);
    switch (button) {
        case 1: handleControllerButton(SDL_CONTROLLER_BUTTON_A); break; // Cross
        case 2: handleControllerButton(SDL_CONTROLLER_BUTTON_B); break; // Circle
        case 0: handleControllerButton(SDL_CONTROLLER_BUTTON_X); break; // Square
        case 3: handleControllerButton(SDL_CONTROLLER_BUTTON_Y); break; // Triangle
        case 9: handleControllerButton(SDL_CONTROLLER_BUTTON_START); break; // Options
        default: break;
    }
}

static void handleHat(Uint8 value) {
    lastInputMessage = "RAW HAT " + std::to_string(value);
    if (value & SDL_HAT_UP) handleControllerButton(SDL_CONTROLLER_BUTTON_DPAD_UP);
    else if (value & SDL_HAT_DOWN) handleControllerButton(SDL_CONTROLLER_BUTTON_DPAD_DOWN);
    if (value & SDL_HAT_LEFT) handleControllerButton(SDL_CONTROLLER_BUTTON_DPAD_LEFT);
    else if (value & SDL_HAT_RIGHT) handleControllerButton(SDL_CONTROLLER_BUTTON_DPAD_RIGHT);
}

static void handleRawAxis(Uint8 axis, Sint16 value) {
    lastInputMessage = "RAW AXIS " + std::to_string(axis);
    const int threshold = 16000;
    const int nowDirection = value < -threshold ? -1 : (value > threshold ? 1 : 0);
    int* previousDirection = nullptr;
    if (axis == 0) previousDirection = &rawAxisX;
    if (axis == 1) previousDirection = &rawAxisY;
    if (!previousDirection) return;

    if (nowDirection == 0) {
        *previousDirection = 0;
        return;
    }
    if (nowDirection == *previousDirection) return;

    const Uint32 now = SDL_GetTicks();
    if (now - lastAxisMoveTicks < 110) return;
    lastAxisMoveTicks = now;
    *previousDirection = nowDirection;

    if (axis == 0) {
        handleControllerButton(nowDirection < 0
            ? SDL_CONTROLLER_BUTTON_DPAD_LEFT
            : SDL_CONTROLLER_BUTTON_DPAD_RIGHT);
    } else {
        handleControllerButton(nowDirection < 0
            ? SDL_CONTROLLER_BUTTON_DPAD_UP
            : SDL_CONTROLLER_BUTTON_DPAD_DOWN);
    }
}

static void handleKeyboard(SDL_Keycode key) {
    if (key == SDLK_ESCAPE) {
        goBack();
        return;
    }
    if (key == SDLK_UP) handleControllerButton(SDL_CONTROLLER_BUTTON_DPAD_UP);
    else if (key == SDLK_DOWN) handleControllerButton(SDL_CONTROLLER_BUTTON_DPAD_DOWN);
    else if (key == SDLK_LEFT) handleControllerButton(SDL_CONTROLLER_BUTTON_DPAD_LEFT);
    else if (key == SDLK_RIGHT) handleControllerButton(SDL_CONTROLLER_BUTTON_DPAD_RIGHT);
    else if (key == SDLK_RETURN || key == SDLK_SPACE) handleControllerButton(SDL_CONTROLLER_BUTTON_A);
    else if (key == SDLK_BACKSPACE) handleControllerButton(SDL_CONTROLLER_BUTTON_B);
    else if (key == SDLK_i) handleControllerButton(SDL_CONTROLLER_BUTTON_Y);
    else if (key == SDLK_TAB) handleControllerButton(SDL_CONTROLLER_BUTTON_X);
}

// ============================================================
// CONTROLLER DEVICE MANAGEMENT
// ============================================================

static void closeController() {
    if (gameController) {
        SDL_GameControllerClose(gameController);
        gameController = nullptr;
    } else if (rawJoystick) {
        SDL_JoystickClose(rawJoystick);
        rawJoystick = nullptr;
    }
    joystickInstance = -1;
    usingGameController = false;
    controllerConnected = false;
    controllerName = "NO CONTROLLER DETECTED";
}

static bool openControllerDevice(int deviceIndex) {
    if (deviceIndex < 0 || deviceIndex >= SDL_NumJoysticks()) return false;

    closeController();
    const char* rawName = SDL_JoystickNameForIndex(deviceIndex);
    controllerName = rawName ? rawName : "UNNAMED CONTROLLER";

    if (SDL_IsGameController(deviceIndex)) {
        gameController = SDL_GameControllerOpen(deviceIndex);
        if (gameController) {
            usingGameController = true;
            rawJoystick = nullptr;
            SDL_Joystick* base = SDL_GameControllerGetJoystick(gameController);
            joystickInstance = base ? SDL_JoystickInstanceID(base) : -1;
            controllerConnected = true;
            const char* mappedName = SDL_GameControllerName(gameController);
            if (mappedName) controllerName = mappedName;
            lastInputMessage = "MAPPED PAD READY";
            setStatus("CONTROLLER CONNECTED: " + controllerName);
            return true;
        }
    }

    // Crucial fallback: open a plain SDL_Joystick even when no mapping exists.
    rawJoystick = SDL_JoystickOpen(deviceIndex);
    if (rawJoystick) {
        usingGameController = false;
        joystickInstance = SDL_JoystickInstanceID(rawJoystick);
        controllerConnected = true;
        lastInputMessage = "RAW JOYSTICK READY";
        setStatus("RAW CONTROLLER CONNECTED: " + controllerName);
        return true;
    }

    controllerConnected = false;
    controllerName = "CONTROLLER OPEN FAILED";
    setStatus(std::string("CONTROLLER OPEN FAILED: ") + SDL_GetError());
    return false;
}

static bool initializeSDL() {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER) != 0) {
        writeStatus(std::string("SDL INIT FAILED: ") + SDL_GetError());
        return false;
    }

    SDL_JoystickEventState(SDL_ENABLE);
    SDL_GameControllerEventState(SDL_ENABLE);

    // Prefer desktop fullscreen so the game display's native resolution is used.
    window = SDL_CreateWindow("AETHER",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        UI_W, UI_H, SDL_WINDOW_FULLSCREEN_DESKTOP);

    if (window) {
        fullscreenActive = true;
    } else {
        SDL_ClearError();
        window = SDL_CreateWindow("AETHER",
            SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
            UI_W, UI_H, SDL_WINDOW_FULLSCREEN);
        if (window) fullscreenActive = true;
    }

    if (!window) {
        SDL_ClearError();
        window = SDL_CreateWindow("AETHER",
            SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
            UI_W, UI_H, 0);
        fullscreenActive = false;
    }

    if (!window) {
        writeStatus(std::string("SDL WINDOW FAILED: ") + SDL_GetError());
        return false;
    }

    windowSurface = SDL_GetWindowSurface(window);
    if (!windowSurface) {
        writeStatus(std::string("SDL WINDOW SURFACE FAILED: ") + SDL_GetError());
        return false;
    }

    renderer = SDL_CreateSoftwareRenderer(windowSurface);
    if (!renderer) {
        writeStatus(std::string("SDL SOFTWARE RENDERER FAILED: ") + SDL_GetError());
        return false;
    }

    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    if (SDL_RenderSetLogicalSize(renderer, UI_W, UI_H) != 0) {
        // Rendering still works at the window size if logical scaling is unavailable.
        writeStatus(std::string("LOGICAL SCALE UNAVAILABLE: ") + SDL_GetError());
    }

    connectedJoystickCount = SDL_NumJoysticks();
    for (int i = 0; i < connectedJoystickCount; ++i) {
        if (openControllerDevice(i)) break;
    }
    if (!controllerConnected) {
        setStatus("AETHER READY - CONNECT CONTROLLER");
    }

    return true;
}

// ============================================================
// MAIN LOOP
// ============================================================

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    ensureDirectories();
    loadSettings();

    if (!initializeSDL()) {
        closeController();
        if (renderer) SDL_DestroyRenderer(renderer);
        if (window) SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    currentDirectory = WALLPAPER_ROOT;
    refreshDirectory();
    if (controllerConnected)
        setStatus(std::string("AETHER READY - ") + (fullscreenActive ? "FULLSCREEN" : "WINDOWED FALLBACK"));
    else
        setStatus("AETHER READY - NO CONTROLLER DETECTED");

    lastFrameTicks = SDL_GetTicks();
    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            switch (event.type) {
                case SDL_QUIT:
                    running = false;
                    break;

                case SDL_KEYDOWN:
                    if ((event.key.keysym.sym == SDLK_ESCAPE) && event.key.repeat) break;
                    handleKeyboard(event.key.keysym.sym);
                    break;

                case SDL_CONTROLLERBUTTONDOWN:
                    if (usingGameController) {
                        lastInputMessage = "MAPPED BUTTON " + std::to_string(event.cbutton.button);
                        handleControllerButton(static_cast<SDL_GameControllerButton>(event.cbutton.button));
                    }
                    break;

                case SDL_JOYBUTTONDOWN:
                    if (!usingGameController && event.jbutton.which == joystickInstance)
                        handleRawJoystickButton(event.jbutton.button);
                    break;

                case SDL_JOYHATMOTION:
                    if (!usingGameController && event.jhat.which == joystickInstance)
                        handleHat(event.jhat.value);
                    break;

                case SDL_JOYAXISMOTION:
                    if (!usingGameController && event.jaxis.which == joystickInstance)
                        handleRawAxis(event.jaxis.axis, event.jaxis.value);
                    break;

                case SDL_CONTROLLERDEVICEADDED:
                    if (!controllerConnected) openControllerDevice(event.cdevice.which);
                    break;

                case SDL_JOYDEVICEADDED:
                    if (!controllerConnected) openControllerDevice(event.jdevice.which);
                    break;

                case SDL_CONTROLLERDEVICEREMOVED:
                    if (usingGameController && event.cdevice.which == joystickInstance) {
                        closeController();
                        connectedJoystickCount = SDL_NumJoysticks();
                        for (int i = 0; i < connectedJoystickCount; ++i) {
                            if (openControllerDevice(i)) break;
                        }
                    }
                    break;

                case SDL_JOYDEVICEREMOVED:
                    if (!usingGameController && event.jdevice.which == joystickInstance) {
                        closeController();
                        connectedJoystickCount = SDL_NumJoysticks();
                        for (int i = 0; i < connectedJoystickCount; ++i) {
                            if (openControllerDevice(i)) break;
                        }
                    }
                    break;

                default:
                    break;
            }
        }

        drawInterface();

        const Uint32 now = SDL_GetTicks();
        const Uint32 frameElapsed = now - lastFrameTicks;
        if (frameElapsed < 16) SDL_Delay(16 - frameElapsed);
        lastFrameTicks = SDL_GetTicks();
    }

    saveSettings();
    writeStatus("AETHER EXITED");
    closeController();
    if (renderer) SDL_DestroyRenderer(renderer);
    if (window) SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
