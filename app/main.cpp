
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>

#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>

#include <SDL.h>
#include <SDL_image.h>

#include <GoldHEN.h>

// ============================================================
// AETHER - PS4 wallpaper manager
// Title ID: AETH00001
//
// This application currently provides:
// - SDL2 controller-driven interface
// - Wallpaper file browser
// - USB/data storage switching
// - PNG/JPG import
// - Settings persistence
// - PRX deployment and GoldHEN load request
//
// The current Aether PRX is a diagnostic foundation.
// Actual SceShellUI wallpaper composition is not implemented.
// ============================================================

static constexpr int SCREEN_W = 1280;
static constexpr int SCREEN_H = 720;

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

// ============================================================
// DATA
// ============================================================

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
static SDL_GameController* controller = nullptr;

static std::vector<FileEntry> entries;

static std::string currentDirectory = "/data";
static std::string importRoot = "/mnt/usb0";
static std::string selectedFile;

static std::string statusMessage = "AETHER READY";

static int selectedEntry = 0;
static int selectedMenu = 0;
static int storageIndex = 0;

static bool running = true;
static bool browserOpen = false;
static bool settingsOpen = false;

// ============================================================
// FILESYSTEM HELPERS
// ============================================================

static bool pathExists(const std::string& path) {
    struct stat st {};
    return stat(path.c_str(), &st) == 0;
}

static bool isDirectory(const std::string& path) {
    struct stat st {};
    if (stat(path.c_str(), &st) != 0) {
        return false;
    }

    return S_ISDIR(st.st_mode);
}

static bool makeDirectory(const char* path) {
    if (mkdir(path, 0777) == 0) {
        return true;
    }

    return errno == EEXIST;
}

static bool ensureDirectories() {
    makeDirectory(APP_ROOT);
    makeDirectory(WALLPAPER_ROOT);
    makeDirectory("/data/GoldHEN");
    makeDirectory("/data/GoldHEN/plugins");

    return isDirectory(WALLPAPER_ROOT);
}

static std::string joinPath(
    const std::string& a,
    const std::string& b
) {
    if (a.empty()) {
        return b;
    }

    if (a.back() == '/') {
        return a + b;
    }

    return a + "/" + b;
}

static std::string fileExtension(const std::string& name) {
    size_t dot = name.find_last_of('.');

    if (dot == std::string::npos) {
        return "";
    }

    std::string ext = name.substr(dot);

    std::transform(
        ext.begin(),
        ext.end(),
        ext.begin(),
        [](unsigned char c) {
            return static_cast<char>(tolower(c));
        }
    );

    return ext;
}

static bool supportedImage(const std::string& name) {
    const std::string ext = fileExtension(name);

    return ext == ".png" ||
           ext == ".jpg" ||
           ext == ".jpeg";
}

static bool supportedWallpaper(const std::string& name) {
    const std::string ext = fileExtension(name);

    return supportedImage(name) ||
           ext == ".mp4" ||
           ext == ".webm";
}

// ============================================================
// FILE COPYING
// ============================================================

static bool copyFile(
    const std::string& source,
    const std::string& destination
) {
    int in = open(source.c_str(), O_RDONLY);

    if (in < 0) {
        return false;
    }

    int out = open(
        destination.c_str(),
        O_WRONLY | O_CREAT | O_TRUNC,
        0666
    );

    if (out < 0) {
        close(in);
        return false;
    }

    char buffer[16384];
    bool success = true;

    while (true) {
        ssize_t bytesRead = read(in, buffer, sizeof(buffer));

        if (bytesRead == 0) {
            break;
        }

        if (bytesRead < 0) {
            if (errno == EINTR) {
                continue;
            }

            success = false;
            break;
        }

        ssize_t offset = 0;

        while (offset < bytesRead) {
            ssize_t bytesWritten = write(
                out,
                buffer + offset,
                static_cast<size_t>(bytesRead - offset)
            );

            if (bytesWritten < 0) {
                if (errno == EINTR) {
                    continue;
                }

                success = false;
                break;
            }

            offset += bytesWritten;
        }

        if (!success) {
            break;
        }
    }

    if (close(in) != 0) {
        success = false;
    }

    if (close(out) != 0) {
        success = false;
    }

    if (!success) {
        unlink(destination.c_str());
    }

    return success;
}

// ============================================================
// SETTINGS
// ============================================================

static void saveSettings() {
    FILE* file = fopen(SETTINGS_FILE, "w");

    if (!file) {
        statusMessage = "SETTINGS SAVE FAILED";
        return;
    }

    fprintf(
        file,
        "%d %d %d %d %d %d %d %d %d\n",
        settings.loop ? 1 : 0,
        settings.hud ? 1 : 0,
        settings.parallax ? 1 : 0,
        settings.effects ? 1 : 0,
        settings.speed,
        settings.brightness,
        settings.contrast,
        settings.saturation,
        settings.selectedWallpaper
    );

    fclose(file);
    statusMessage = "SETTINGS SAVED";
}

static void loadSettings() {
    FILE* file = fopen(SETTINGS_FILE, "r");

    if (!file) {
        return;
    }

    int loopValue = 1;
    int hudValue = 1;
    int parallaxValue = 1;
    int effectsValue = 1;

    int speedValue = 50;
    int brightnessValue = 50;
    int contrastValue = 50;
    int saturationValue = 50;
    int wallpaperValue = 0;

    int count = fscanf(
        file,
        "%d %d %d %d %d %d %d %d %d",
        &loopValue,
        &hudValue,
        &parallaxValue,
        &effectsValue,
        &speedValue,
        &brightnessValue,
        &contrastValue,
        &saturationValue,
        &wallpaperValue
    );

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
// STATUS
// ============================================================

static void writeStatus(const std::string& message) {
    FILE* file = fopen(STATUS_FILE, "w");

    if (!file) {
        return;
    }

    fprintf(file, "%s\n", message.c_str());
    fclose(file);
}

static void setStatus(const std::string& message) {
    statusMessage = message;
    writeStatus(message);
}

// ============================================================
// DIRECTORY BROWSER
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
        std::string name = item->d_name;

        if (name == "." || name == "..") {
            continue;
        }

        std::string fullPath = joinPath(currentDirectory, name);

        struct stat st {};

        if (stat(fullPath.c_str(), &st) != 0) {
            continue;
        }

        FileEntry entry;
        entry.name = name;
        entry.path = fullPath;
        entry.directory = S_ISDIR(st.st_mode);

        entries.push_back(entry);
    }

    closedir(dir);

    std::sort(
        entries.begin(),
        entries.end(),
        [](const FileEntry& a, const FileEntry& b) {
            if (a.directory != b.directory) {
                return a.directory > b.directory;
            }

            return a.name < b.name;
        }
    );

    setStatus(
        "BROWSING " +
        currentDirectory +
        " - " +
        std::to_string(entries.size()) +
        " ITEMS"
    );
}

static void openSelectedEntry() {
    if (selectedEntry < 0 ||
        selectedEntry >= static_cast<int>(entries.size())) {
        return;
    }

    const FileEntry& entry = entries[selectedEntry];

    if (entry.directory) {
        currentDirectory = entry.path;
        refreshDirectory();
        return;
    }

    if (supportedWallpaper(entry.name)) {
        selectedFile = entry.path;
        setStatus("SELECTED: " + entry.name);
    } else {
        setStatus("UNSUPPORTED FILE");
    }
}

static void goToParentDirectory() {
    if (currentDirectory == "/") {
        return;
    }

    size_t slash = currentDirectory.find_last_of('/');

    if (slash == std::string::npos || slash == 0) {
        currentDirectory = "/";
    } else {
        currentDirectory.resize(slash);
    }

    refreshDirectory();
}

// ============================================================
// STORAGE ROOT SWITCHING
// ============================================================

static void cycleStorageRoot() {
    storageIndex++;

    if (storageIndex >= STORAGE_ROOT_COUNT) {
        storageIndex = 0;
    }

    importRoot = STORAGE_ROOTS[storageIndex];
    currentDirectory = importRoot;

    refreshDirectory();

    setStatus("STORAGE LOCATION CHANGED: " + importRoot);
}

// ============================================================
// WALLPAPER IMPORT
// ============================================================

static bool importSelectedWallpaper() {
    if (selectedFile.empty()) {
        setStatus("NO FILE SELECTED");
        return false;
    }

    const std::string name =
        selectedFile.substr(selectedFile.find_last_of('/') + 1);

    if (!supportedWallpaper(name)) {
        setStatus("UNSUPPORTED WALLPAPER FORMAT");
        return false;
    }

    if (!ensureDirectories()) {
        setStatus("WALLPAPER DIRECTORY UNAVAILABLE");
        return false;
    }

    const std::string destination =
        joinPath(WALLPAPER_ROOT, name);

    if (selectedFile == destination) {
        setStatus("FILE ALREADY IN WALLPAPER LIBRARY");
        return false;
    }

    if (!copyFile(selectedFile, destination)) {
        setStatus("IMPORT FAILED");
        return false;
    }

    setStatus("IMPORTED: " + name);
    return true;
}

// ============================================================
// PRX INSTALLATION / GOLDHEN
// ============================================================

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

    // GoldHEN SDK API:
    // int sys_sdk_proc_prx_load(char* process_name, char* prx_path)
    //
    // The SDK targets the process by name. This requests loading
    // the installed PRX into SceShellUI.

    char processName[] = "SceShellUI";
    char pluginPath[] = "/data/GoldHEN/plugins/Aether.prx";

    int result = sys_sdk_proc_prx_load(
        processName,
        pluginPath
    );

    if (result < 0) {
        setStatus(
            "GOLDHEN PRX LOAD REQUEST FAILED: " +
            std::to_string(result)
        );

        return false;
    }

    setStatus(
        "GOLDHEN ACCEPTED PRX LOAD REQUEST: " +
        std::to_string(result)
    );

    return true;
}

static void deployAndLoadPlugin() {
    if (!installPlugin()) {
        return;
    }

    requestPluginLoad();
}

// ============================================================
// DRAWING
// ============================================================

static void setColor(
    Uint8 r,
    Uint8 g,
    Uint8 b,
    Uint8 a = 255
) {
    SDL_SetRenderDrawColor(renderer, r, g, b, a);
}

static void fillRect(
    int x,
    int y,
    int w,
    int h,
    Uint8 r,
    Uint8 g,
    Uint8 b,
    Uint8 a = 255
) {
    setColor(r, g, b, a);

    SDL_Rect rect { x, y, w, h };
    SDL_RenderFillRect(renderer, &rect);
}

static void drawLine(
    int x1,
    int y1,
    int x2,
    int y2,
    Uint8 r,
    Uint8 g,
    Uint8 b
) {
    setColor(r, g, b);
    SDL_RenderDrawLine(renderer, x1, y1, x2, y2);
}

static void drawText(
    int x,
    int y,
    const std::string& value,
    Uint8 r = 220,
    Uint8 g = 240,
    Uint8 b = 255
) {
    // Minimal built-in 5x7 font for A-Z, 0-9 and common symbols.
    // No external font asset is required.

    static const uint8_t font[][5] = {
        {0x7E,0x11,0x11,0x11,0x7E}, // A
        {0x7F,0x49,0x49,0x49,0x36}, // B
        {0x3E,0x41,0x41,0x41,0x22}, // C
        {0x7F,0x41,0x41,0x22,0x1C}, // D
        {0x7F,0x49,0x49,0x49,0x41}, // E
        {0x7F,0x09,0x09,0x09,0x01}, // F
        {0x3E,0x41,0x49,0x49,0x7A}, // G
        {0x7F,0x08,0x08,0x08,0x7F}, // H
        {0x00,0x41,0x7F,0x41,0x00}, // I
        {0x20,0x40,0x41,0x3F,0x01}, // J
        {0x7F,0x08,0x14,0x22,0x41}, // K
        {0x7F,0x40,0x40,0x40,0x40}, // L
        {0x7F,0x02,0x0C,0x02,0x7F}, // M
        {0x7F,0x04,0x08,0x10,0x7F}, // N
        {0x3E,0x41,0x41,0x41,0x3E}, // O
        {0x7F,0x09,0x09,0x09,0x06}, // P
        {0x3E,0x41,0x51,0x21,0x5E}, // Q
        {0x7F,0x09,0x19,0x29,0x46}, // R
        {0x46,0x49,0x49,0x49,0x31}, // S
        {0x01,0x01,0x7F,0x01,0x01}, // T
        {0x3F,0x40,0x40,0x40,0x3F}, // U
        {0x1F,0x20,0x40,0x20,0x1F}, // V
        {0x3F,0x40,0x38,0x40,0x3F}, // W
        {0x63,0x14,0x08,0x14,0x63}, // X
        {0x07,0x08,0x70,0x08,0x07}, // Y
        {0x61,0x51,0x49,0x45,0x43}, // Z
        {0x3E,0x45,0x49,0x51,0x3E}, // 0
        {0x00,0x42,0x7F,0x40,0x00}, // 1
        {0x42,0x61,0x51,0x49,0x46}, // 2
        {0x21,0x41,0x45,0x4B,0x31}, // 3
        {0x18,0x14,0x12,0x7F,0x10}, // 4
        {0x27,0x45,0x45,0x45,0x39}, // 5
        {0x3C,0x4A,0x49,0x49,0x30}, // 6
        {0x01,0x71,0x09,0x05,0x03}, // 7
        {0x36,0x49,0x49,0x49,0x36}, // 8
        {0x06,0x49,0x49,0x29,0x1E}, // 9
    };

    for (size_t i = 0; i < value.size(); ++i) {
        char c = value[i];

        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }

        int index = -1;

        if (c >= 'A' && c <= 'Z') {
            index = c - 'A';
        } else if (c >= '0' && c <= '9') {
            index = 26 + c - '0';
        }

        if (index < 0) {
            continue;
        }

        for (int col = 0; col < 5; ++col) {
            for (int row = 0; row < 7; ++row) {
                if (font[index][col] & (1 << row)) {
                    fillRect(
                        x + static_cast<int>(i) * 8 + col,
                        y + row,
                        1,
                        1,
                        r,
                        g,
                        b
                    );
                }
            }
        }
    }
}

static void drawHeader() {
    fillRect(0, 0, SCREEN_W, 88, 5, 10, 18);
    fillRect(0, 86, SCREEN_W, 2, 0, 210, 230);

    drawText(42, 28, "AETHER", 0, 220, 245);
    drawText(190, 32, "PS4 WALLPAPER MANAGER", 150, 180, 195);

    drawText(
        SCREEN_W - 300,
        32,
        "AETH00001",
        100,
        180,
        195
    );
}

static void drawFooter() {
    fillRect(0, SCREEN_H - 58, SCREEN_W, 58, 5, 10, 18);

    drawText(
        35,
        SCREEN_H - 35,
        "X SELECT   O BACK   TRIANGLE IMPORT   SQUARE STORAGE",
        110,
        210,
        225
    );
}

static void drawHome() {
    fillRect(0, 88, SCREEN_W, SCREEN_H - 146, 8, 13, 23);

    drawText(65, 145, "WALLPAPER LIBRARY", 0, 220, 240);
    drawText(65, 185, "MANAGE YOUR WALLPAPERS AND LIVE WALLPAPER PLUGIN");

    const char* menu[] = {
        "BROWSE WALLPAPERS",
        "IMPORT FROM STORAGE",
        "SETTINGS",
        "INSTALL AND LOAD AETHER PRX",
        "SAVE SETTINGS",
        "EXIT AETHER"
    };

    for (int i = 0; i < 6; ++i) {
        const int y = 260 + i * 55;

        if (selectedMenu == i) {
            fillRect(55, y - 12, 690, 42, 0, 65, 80);
            drawText(75, y, menu[i], 255, 255, 255);
        } else {
            drawText(75, y, menu[i], 130, 160, 180);
        }
    }

    fillRect(810, 160, 400, 350, 10, 22, 36);
    fillRect(810, 160, 3, 350, 0, 210, 230);

    drawText(840, 195, "SYSTEM STATUS", 0, 220, 240);
    drawText(840, 245, "STORAGE");
    drawText(840, 275, importRoot);
    drawText(840, 330, "WALLPAPER DIRECTORY");
    drawText(840, 360, WALLPAPER_ROOT);
    drawText(840, 420, "SELECTED FILE");
    drawText(
        840,
        450,
        selectedFile.empty() ? "NONE" : "SELECTED",
        180,
        220,
        230
    );
}

static void drawBrowser() {
    fillRect(0, 88, SCREEN_W, SCREEN_H - 146, 8, 13, 23);

    drawText(45, 115, "FILE BROWSER", 0, 220, 240);
    drawText(45, 150, currentDirectory);

    const int visibleRows = 15;
    const int start = std::max(0, selectedEntry - visibleRows + 1);

    for (int i = start;
         i < static_cast<int>(entries.size()) &&
         i < start + visibleRows;
         ++i) {

        const int y = 195 + (i - start) * 30;

        if (i == selectedEntry) {
            fillRect(35, y - 8, 900, 25, 0, 65, 80);
        }

        std::string label =
            entries[i].directory ? "[DIR] " : "       ";

        label += entries[i].name;

        if (label.size() > 85) {
            label.resize(85);
        }

        drawText(
            55,
            y,
            label,
            i == selectedEntry ? 255 : 145,
            i == selectedEntry ? 255 : 180,
            i == selectedEntry ? 255 : 195
        );
    }

    drawText(
        990,
        200,
        "STORAGE",
        0,
        220,
        240
    );

    drawText(
        990,
        240,
        importRoot
    );

    drawText(
        990,
        310,
        "SUPPORTED",
        0,
        220,
        240
    );

    drawText(990, 345, "PNG");
    drawText(990, 375, "JPG");
    drawText(990, 405, "JPEG");
    drawText(990, 435, "MP4");
    drawText(990, 465, "WEBM");
}

static void drawSettings() {
    fillRect(0, 88, SCREEN_W, SCREEN_H - 146, 8, 13, 23);

    drawText(50, 125, "AETHER SETTINGS", 0, 220, 240);

    const std::string options[] = {
        std::string("LOOP: ") + (settings.loop ? "ON" : "OFF"),
        std::string("HUD: ") + (settings.hud ? "ON" : "OFF"),
        std::string("PARALLAX: ") + (settings.parallax ? "ON" : "OFF"),
        std::string("EFFECTS: ") + (settings.effects ? "ON" : "OFF"),
        "SPEED: " + std::to_string(settings.speed),
        "BRIGHTNESS: " + std::to_string(settings.brightness),
        "CONTRAST: " + std::to_string(settings.contrast),
        "SATURATION: " + std::to_string(settings.saturation)
    };

    for (int i = 0; i < 8; ++i) {
        const int y = 190 + i * 48;

        if (selectedMenu == i) {
            fillRect(40, y - 10, 600, 35, 0, 65, 80);
        }

        drawText(
            65,
            y,
            options[i],
            selectedMenu == i ? 255 : 150,
            selectedMenu == i ? 255 : 185,
            selectedMenu == i ? 255 : 200
        );
    }

    drawText(
        760,
        210,
        "LEFT / RIGHT TO CHANGE",
        0,
        220,
        240
    );

    drawText(
        760,
        250,
        "CROSS TO TOGGLE",
        150,
        190,
        205
    );

    drawText(
        760,
        290,
        "CIRCLE TO RETURN",
        150,
        190,
        205
    );
}

static void drawInterface() {
    setColor(4, 8, 15);
    SDL_RenderClear(renderer);

    drawHeader();

    if (browserOpen) {
        drawBrowser();
    } else if (settingsOpen) {
        drawSettings();
    } else {
        drawHome();
    }

    drawFooter();

    if (settings.hud) {
        fillRect(0, SCREEN_H - 80, SCREEN_W, 2, 0, 140, 160);

        drawText(
            35,
            SCREEN_H - 68,
            statusMessage.substr(0, 100),
            0,
            210,
            225
        );
    }

    SDL_RenderPresent(renderer);
}

// ============================================================
// SETTINGS CONTROLS
// ============================================================

static void changeSetting(int direction) {
    switch (selectedMenu) {
        case 0:
            settings.loop = !settings.loop;
            break;

        case 1:
            settings.hud = !settings.hud;
            break;

        case 2:
            settings.parallax = !settings.parallax;
            break;

        case 3:
            settings.effects = !settings.effects;
            break;

        case 4:
            settings.speed = std::clamp(
                settings.speed + direction * 5,
                0,
                100
            );
            break;

        case 5:
            settings.brightness = std::clamp(
                settings.brightness + direction * 5,
                0,
                100
            );
            break;

        case 6:
            settings.contrast = std::clamp(
                settings.contrast + direction * 5,
                0,
                100
            );
            break;

        case 7:
            settings.saturation = std::clamp(
                settings.saturation + direction * 5,
                0,
                100
            );
            break;
    }

    setStatus("SETTING UPDATED");
}

// ============================================================
// CONTROLLER INPUT
// ============================================================

static void handleButton(SDL_GameControllerButton button) {
    if (settingsOpen) {
        switch (button) {
            case SDL_CONTROLLER_BUTTON_DPAD_UP:
                selectedMenu = std::max(0, selectedMenu - 1);
                break;

            case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
                selectedMenu = std::min(7, selectedMenu + 1);
                break;

            case SDL_CONTROLLER_BUTTON_DPAD_LEFT:
                changeSetting(-1);
                break;

            case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
                changeSetting(1);
                break;

            case SDL_CONTROLLER_BUTTON_A:
                if (selectedMenu <= 3) {
                    changeSetting(1);
                } else {
                    changeSetting(1);
                }
                break;

            case SDL_CONTROLLER_BUTTON_B:
                settingsOpen = false;
                selectedMenu = 0;
                break;

            case SDL_CONTROLLER_BUTTON_X:
                saveSettings();
                break;

            default:
                break;
        }

        return;
    }

    if (browserOpen) {
        switch (button) {
            case SDL_CONTROLLER_BUTTON_DPAD_UP:
                selectedEntry = std::max(0, selectedEntry - 1);
                break;

            case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
                if (!entries.empty()) {
                    selectedEntry = std::min(
                        static_cast<int>(entries.size()) - 1,
                        selectedEntry + 1
                    );
                }
                break;

            case SDL_CONTROLLER_BUTTON_A:
                openSelectedEntry();
                break;

            case SDL_CONTROLLER_BUTTON_B:
                goToParentDirectory();
                break;

            case SDL_CONTROLLER_BUTTON_Y:
                importSelectedWallpaper();
                break;

            case SDL_CONTROLLER_BUTTON_X:
                cycleStorageRoot();
                break;

            case SDL_CONTROLLER_BUTTON_START:
                browserOpen = false;
                break;

            default:
                break;
        }

        return;
    }

    switch (button) {
        case SDL_CONTROLLER_BUTTON_DPAD_UP:
            selectedMenu = std::max(0, selectedMenu - 1);
            break;

        case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
            selectedMenu = std::min(5, selectedMenu + 1);
            break;

        case SDL_CONTROLLER_BUTTON_A:
            switch (selectedMenu) {
                case 0:
                    browserOpen = true;
                    currentDirectory = WALLPAPER_ROOT;
                    refreshDirectory();
                    break;

                case 1:
                    browserOpen = true;
                    currentDirectory = importRoot;
                    refreshDirectory();
                    break;

                case 2:
                    settingsOpen = true;
                    selectedMenu = 0;
                    break;

                case 3:
                    deployAndLoadPlugin();
                    break;

                case 4:
                    saveSettings();
                    break;

                case 5:
                    running = false;
                    break;
            }
            break;

        case SDL_CONTROLLER_BUTTON_X:
            cycleStorageRoot();
            break;

        default:
            break;
    }
}

// ============================================================
// KEYBOARD INPUT - USEFUL FOR TESTING
// ============================================================

static void handleKeyboard(SDL_Keycode key) {
    if (key == SDLK_ESCAPE) {
        if (browserOpen) {
            browserOpen = false;
        } else if (settingsOpen) {
            settingsOpen = false;
        } else {
            running = false;
        }

        return;
    }

    if (key == SDLK_UP) {
        handleButton(SDL_CONTROLLER_BUTTON_DPAD_UP);
    } else if (key == SDLK_DOWN) {
        handleButton(SDL_CONTROLLER_BUTTON_DPAD_DOWN);
    } else if (key == SDLK_LEFT) {
        handleButton(SDL_CONTROLLER_BUTTON_DPAD_LEFT);
    } else if (key == SDLK_RIGHT) {
        handleButton(SDL_CONTROLLER_BUTTON_DPAD_RIGHT);
    } else if (key == SDLK_RETURN) {
        handleButton(SDL_CONTROLLER_BUTTON_A);
    } else if (key == SDLK_BACKSPACE) {
        handleButton(SDL_CONTROLLER_BUTTON_B);
    } else if (key == SDLK_i) {
        handleButton(SDL_CONTROLLER_BUTTON_Y);
    } else if (key == SDLK_TAB) {
        handleButton(SDL_CONTROLLER_BUTTON_X);
    }
}

// ============================================================
// SDL INITIALIZATION
// ============================================================

static bool initializeSDL() {
    if (SDL_Init(
        SDL_INIT_VIDEO |
        SDL_INIT_GAMECONTROLLER |
        SDL_INIT_JOYSTICK
    ) != 0) {
        return false;
    }

    window = SDL_CreateWindow(
        "AETHER",
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
        SCREEN_W,
        SCREEN_H,
        SDL_WINDOW_SHOWN
    );

    if (!window) {
        return false;
    }

    renderer = SDL_CreateRenderer(
        window,
        -1,
        SDL_RENDERER_ACCELERATED |
        SDL_RENDERER_PRESENTVSYNC
    );

    if (!renderer) {
        renderer = SDL_CreateRenderer(
            window,
            -1,
            SDL_RENDERER_SOFTWARE
        );
    }

    if (!renderer) {
        return false;
    }

    SDL_SetRenderDrawBlendMode(
        renderer,
        SDL_BLENDMODE_BLEND
    );

    IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG);

    for (int i = 0; i < SDL_NumJoysticks(); ++i) {
        if (SDL_IsGameController(i)) {
            controller = SDL_GameControllerOpen(i);

            if (controller) {
                break;
            }
        }
    }

    return true;
}

// ============================================================
// MAIN
// ============================================================

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    ensureDirectories();
    loadSettings();

    if (!initializeSDL()) {
        writeStatus("SDL INITIALIZATION FAILED");

        if (renderer) {
            SDL_DestroyRenderer(renderer);
        }

        if (window) {
            SDL_DestroyWindow(window);
        }

        IMG_Quit();
        SDL_Quit();

        return 1;
    }

    currentDirectory = WALLPAPER_ROOT;
    refreshDirectory();

    setStatus("AETHER INITIALIZED");

    while (running) {
        SDL_Event event;

        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT) {
                running = false;
            }

            if (event.type == SDL_CONTROLLERBUTTONDOWN) {
                handleButton(
                    static_cast<SDL_GameControllerButton>(
                        event.cbutton.button
                    )
                );
            }

            if (event.type == SDL_KEYDOWN) {
                handleKeyboard(event.key.keysym.sym);
            }

            if (event.type == SDL_CONTROLLERDEVICEADDED) {
                if (!controller &&
                    SDL_IsGameController(event.cdevice.which)) {
                    controller = SDL_GameControllerOpen(
                        event.cdevice.which
                    );
                }
            }

            if (event.type == SDL_CONTROLLERDEVICEREMOVED) {
                if (controller) {
                    SDL_GameControllerClose(controller);
                    controller = nullptr;
                }
            }
        }

        drawInterface();
        SDL_Delay(1);
    }

    saveSettings();

    writeStatus("AETHER EXITED");

    if (controller) {
        SDL_GameControllerClose(controller);
    }

    if (renderer) {
        SDL_DestroyRenderer(renderer);
    }

    if (window) {
        SDL_DestroyWindow(window);
    }

    IMG_Quit();
    SDL_Quit();

    return 0;
}
