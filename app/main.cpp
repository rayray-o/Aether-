
#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>

#include <orbis/libkernel.h>
#include <orbis/Sysmodule.h>

#include <GoldHEN.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <string>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

static constexpr int SW = 1920;
static constexpr int SH = 1080;

static const char* APP_DIR = "/data/Aether";
static const char* WALL_DIR = "/data/Aether/wallpapers";
static const char* PLUGIN_SOURCE = "/app0/assets/Aether.prx";
static const char* PLUGIN_DEST = "/data/GoldHEN/plugins/Aether.prx";
static const char* SETTINGS_FILE = "/data/Aether/settings.cfg";

enum Tab {
    TAB_PRELOADED,
    TAB_LIBRARY,
    TAB_IMPORT,
    TAB_SETTINGS
};

struct FileEntry {
    std::string name;
    std::string path;
    bool directory;
};

struct Settings {
    float depth = 0.45f;
    float smoothing = 0.75f;
    float sensitivity = 0.60f;
    float speed = 1.0f;
    float brightness = 1.0f;
    float contrast = 1.0f;
    float saturation = 1.0f;
    int loop = 0;
    bool vignette = false;
    bool scanlines = false;
    bool blur = false;
    bool hud = false;
};

static SDL_Window* window = nullptr;
static SDL_Renderer* renderer = nullptr;
static SDL_Texture* imagePreview = nullptr;
static SDL_Joystick* joystick = nullptr;

static Tab activeTab = TAB_PRELOADED;
static Settings settings;

static int selected = 0;
static int selectedTheme = 0;
static int selectedSlider = 0;

static float stickX = 0.0f;
static float stickY = 0.0f;
static float animationTime = 0.0f;

static std::string currentDirectory = "/mnt/usb0";
static std::string status = "AETHER INITIALIZED";

static std::vector<FileEntry> entries;

static const char* themes[] = {
    "CYBERPUNK NEON GRID",
    "DEEP SPACE NEBULA",
    "FLUID PLASMA WAVES",
    "AUDIO SPECTRUM"
};

static const char* tabs[] = {
    "PRELOADED",
    "MY LIBRARY",
    "IMPORT",
    "SETTINGS"
};

static void color(Uint8 r, Uint8 g, Uint8 b, Uint8 a = 255) {
    SDL_SetRenderDrawColor(renderer, r, g, b, a);
}

static void fill(int x, int y, int w, int h,
                 Uint8 r, Uint8 g, Uint8 b, Uint8 a = 255) {
    color(r, g, b, a);
    SDL_Rect rect{x, y, w, h};
    SDL_RenderFillRect(renderer, &rect);
}

static void outline(int x, int y, int w, int h,
                    Uint8 r, Uint8 g, Uint8 b) {
    color(r, g, b);
    SDL_Rect rect{x, y, w, h};
    SDL_RenderDrawRect(renderer, &rect);
}

static const Uint8* glyph(char c) {
    static const Uint8 blank[5] = {};
    static const Uint8 font[36][5] = {
        {126,17,17,17,126}, {127,73,73,73,54},
        {62,65,65,65,34}, {127,65,65,34,28},
        {127,73,73,73,65}, {127,9,9,9,1},
        {62,65,73,73,122}, {127,8,8,8,127},
        {0,65,127,65,0}, {32,64,65,63,1},
        {127,8,20,34,65}, {127,64,64,64,64},
        {127,2,12,2,127}, {127,4,8,16,127},
        {62,65,65,65,62}, {127,9,9,9,6},
        {62,65,81,33,94}, {127,9,25,41,70},
        {38,73,73,73,50}, {1,1,127,1,1},
        {63,64,64,64,63}, {31,32,64,32,31},
        {63,64,56,64,63}, {99,20,8,20,99},
        {7,8,112,8,7}, {97,81,73,69,67},

        {62,81,73,69,62}, {0,66,127,64,0},
        {98,81,73,73,70}, {34,65,73,73,54},
        {24,20,18,127,16}, {39,73,73,73,49},
        {62,73,73,73,50}, {1,113,9,5,3},
        {54,73,73,73,54}, {38,73,73,73,62}
    };

    if (c >= 'a' && c <= 'z') c -= 32;
    if (c >= 'A' && c <= 'Z') return font[c - 'A'];
    if (c >= '0' && c <= '9') return font[26 + c - '0'];

    return blank;
}

static void text(const std::string& value, int x, int y,
                 int scale, Uint8 r, Uint8 g, Uint8 b) {
    color(r, g, b);

    int ox = x;

    for (char c : value) {
        if (c == '\n') {
            y += 9 * scale;
            ox = x;
            continue;
        }

        const Uint8* bits = glyph(c);

        for (int col = 0; col < 5; ++col) {
            for (int row = 0; row < 7; ++row) {
                if (bits[col] & (1 << row)) {
                    SDL_Rect p{
                        ox + col * scale,
                        y + row * scale,
                        scale,
                        scale
                    };
                    SDL_RenderFillRect(renderer, &p);
                }
            }
        }

        ox += 6 * scale;
    }
}

static bool exists(const char* path) {
    struct stat st{};
    return stat(path, &st) == 0;
}

static void makeDirectories() {
    mkdir("/data/Aether", 0777);
    mkdir("/data/Aether/wallpapers", 0777);
    mkdir("/data/GoldHEN", 0777);
    mkdir("/data/GoldHEN/plugins", 0777);
}

static void saveSettings() {
    FILE* f = fopen(SETTINGS_FILE, "w");
    if (!f) return;

    fprintf(f,
        "%.4f %.4f %.4f %.4f %.4f %.4f %.4f %d %d %d %d %d\n",
        settings.depth,
        settings.smoothing,
        settings.sensitivity,
        settings.speed,
        settings.brightness,
        settings.contrast,
        settings.saturation,
        settings.loop,
        settings.vignette,
        settings.scanlines,
        settings.blur,
        settings.hud
    );

    fclose(f);
}

static void loadSettings() {
    FILE* f = fopen(SETTINGS_FILE, "r");
    if (!f) return;

    fscanf(f,
        "%f %f %f %f %f %f %f %d %d %d %d %d",
        &settings.depth,
        &settings.smoothing,
        &settings.sensitivity,
        &settings.speed,
        &settings.brightness,
        &settings.contrast,
        &settings.saturation,
        &settings.loop,
        reinterpret_cast<int*>(&settings.vignette),
        reinterpret_cast<int*>(&settings.scanlines),
        reinterpret_cast<int*>(&settings.blur),
        reinterpret_cast<int*>(&settings.hud)
    );

    fclose(f);
}

static bool supported(const std::string& path) {
    std::string ext = path.substr(path.find_last_of('.') == std::string::npos
        ? path.size()
        : path.find_last_of('.'));

    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

    return ext == ".png" || ext == ".jpg" ||
           ext == ".jpeg" || ext == ".mp4" ||
           ext == ".webm";
}

static void refreshDirectory() {
    entries.clear();

    DIR* dir = opendir(currentDirectory.c_str());

    if (!dir) {
        status = "DIRECTORY UNAVAILABLE";
        selected = 0;
        return;
    }

    struct dirent* item;

    while ((item = readdir(dir)) != nullptr) {
        if (!strcmp(item->d_name, ".")) continue;

        std::string path =
            currentDirectory + "/" + item->d_name;

        struct stat st{};

        if (stat(path.c_str(), &st) != 0) continue;

        bool isDirectory = S_ISDIR(st.st_mode);

        if (!isDirectory && !supported(path)) continue;

        entries.push_back({
            item->d_name,
            path,
            isDirectory
        });
    }

    closedir(dir);

    std::sort(entries.begin(), entries.end(),
        [](const FileEntry& a, const FileEntry& b) {
            if (a.directory != b.directory)
                return a.directory > b.directory;
            return a.name < b.name;
        });

    selected = 0;
}

static bool copyFile(const std::string& source,
                     const std::string& destination) {
    FILE* in = fopen(source.c_str(), "rb");
    if (!in) return false;

    FILE* out = fopen(destination.c_str(), "wb");
    if (!out) {
        fclose(in);
        return false;
    }

    char buffer[65536];
    size_t count;
    bool success = true;

    while ((count = fread(buffer, 1, sizeof(buffer), in)) > 0) {
        if (fwrite(buffer, 1, count, out) != count) {
            success = false;
            break;
        }
    }

    if (ferror(in)) success = false;

    fclose(in);
    fclose(out);

    if (!success) unlink(destination.c_str());

    return success;
}

static void importSelected() {
    if (selected < 0 || selected >= (int)entries.size()) return;

    const FileEntry& entry = entries[selected];

    if (entry.directory) {
        currentDirectory = entry.path;
        refreshDirectory();
        status = "OPENED DIRECTORY";
        return;
    }

    if (!supported(entry.path)) {
        status = "UNSUPPORTED FILE";
        return;
    }

    std::string destination =
        std::string(WALL_DIR) + "/" + entry.name;

    if (copyFile(entry.path, destination)) {
        status = "IMPORTED: " + entry.name;
        refreshDirectory();
    } else {
        status = "IMPORT FAILED";
    }
}

static void installAndLoadPlugin() {
    makeDirectories();

    if (!exists(PLUGIN_SOURCE)) {
        status = "EMBEDDED PRX NOT FOUND";
        return;
    }

    if (!copyFile(PLUGIN_SOURCE, PLUGIN_DEST)) {
        status = "PRX INSTALL FAILED";
        return;
    }

    status = "PRX COPIED - REQUESTING SHELL LOAD";

    char processName[] = "SceShellUI";
    char pluginPath[] = "/data/GoldHEN/plugins/Aether.prx";

    int result = sys_sdk_proc_prx_load(processName, pluginPath);

    if (result < 0) {
        char message[80];
        snprintf(message, sizeof(message),
                 "GOLDHEN LOAD FAILED: %08X", result);
        status = message;
        return;
    }

    status = "PRX LOAD REQUEST ACCEPTED";
}

static void drawPanel(int x, int y, int w, int h) {
    fill(x, y, w, h, 13, 15, 23, 245);
    outline(x, y, w, h, 0, 115, 150);
}

static void drawWallpaper(int x, int y, int w, int h, int theme) {
    fill(x, y, w, h, 5, 7, 16);

    float t = animationTime;

    if (theme == 0) {
        for (int i = 0; i < 18; ++i) {
            int yy = y + (i * 55) % h;
            color(0, 90 + (i % 3) * 25, 140);
            SDL_RenderDrawLine(renderer, x, yy, x + w, yy);
        }

        int offset = (int)(t * 50) % 100;

        for (int i = -20; i < 24; ++i) {
            int xx = x + i * 75 + offset;
            color(0, 110, 170);
            SDL_RenderDrawLine(renderer, xx, y, xx, y + h);
        }

        color(0, 220, 255);
        SDL_RenderDrawLine(renderer, x, y + h / 2,
                           x + w, y + h / 2 + (int)(sin(t) * 35));
    }
    else if (theme == 1) {
        for (int i = 0; i < 35; ++i) {
            int cx = x + (i * 137) % w;
            int cy = y + (i * 79) % h;
            int radius = 5 + (i % 6) * 4;

            color(20 + i % 3 * 20, 30, 150 + i % 5 * 15);
            SDL_Rect r{cx-radius, cy-radius, radius*2, radius*2};
            SDL_RenderDrawRect(renderer, &r);
        }

        for (int i = 0; i < 7; ++i) {
            int radius = 25 + i * 35 + (int)(sin(t + i) * 10);
            color(0, 100 + i * 10, 180 + i * 8);
            SDL_Rect r{
                x + w / 2 - radius,
                y + h / 2 - radius,
                radius * 2,
                radius * 2
            };
            SDL_RenderDrawRect(renderer, &r);
        }
    }
    else if (theme == 2) {
        for (int row = 0; row < 20; ++row) {
            int previousX = x;
            int previousY = y + row * h / 20;

            for (int col = 1; col <= 80; ++col) {
                float px = (float)col / 80.0f;
                int xx = x + (int)(px * w);

                float wave =
                    sin(px * 12.0f + t * 1.7f + row * 0.4f) *
                    cos(px * 6.0f - t + row * 0.2f);

                int yy = y + row * h / 20 +
                         (int)(wave * 65.0f);

                color(0, 110 + row * 4, 175 + row * 3);
                SDL_RenderDrawLine(renderer,
                    previousX, previousY, xx, yy);

                previousX = xx;
                previousY = yy;
            }
        }
    }
    else {
        for (int i = 0; i < 64; ++i) {
            float wave = sin(t * 2.0f + i * 0.27f);
            int height = 25 + (int)((wave + 1.0f) * 100);

            int xx = x + i * (w / 64);

            fill(xx, y + h - height,
                 w / 64 - 2, height,
                 0, 130 + (i % 4) * 20, 210);
        }
    }

    if (settings.scanlines) {
        for (int yy = y; yy < y + h; yy += 5)
            fill(x, yy, w, 1, 0, 0, 0, 80);
    }

    if (settings.vignette) {
        outline(x + 5, y + 5, w - 10, h - 10, 0, 30, 55);
        outline(x + 12, y + 12, w - 24, h - 24, 0, 25, 45);
    }

    if (settings.hud) {
        text("AETHER LIVE PREVIEW", x + 20, y + 20,
             2, 0, 220, 255);
        text("DEMO RENDER", x + 20, y + 50,
             1, 150, 190, 210);
    }
}

static void drawTabs() {
    for (int i = 0; i < 4; ++i) {
        int x = 80 + i * 350;

        if (activeTab == i)
            fill(x, 130, 300, 55, 0, 100, 130);
        else
            fill(x, 130, 300, 55, 18, 22, 30);

        text(tabs[i], x + 20, 150, 2,
             activeTab == i ? 255 : 130,
             activeTab == i ? 255 : 150,
             activeTab == i ? 255 : 165);
    }
}

static void drawFileList() {
    int y = 245;

    for (int i = 0; i < (int)entries.size() && i < 14; ++i) {
        bool active = selected == i;

        if (active)
            fill(85, y - 8, 600, 48, 0, 65, 85);

        text(entries[i].directory ? "[DIR]" : "[FILE]",
             105, y, 1, 0, 190, 230);

        std::string name = entries[i].name.substr(0, 34);

        text(name, 175, y, 2,
             active ? 255 : 170,
             active ? 255 : 180,
             active ? 255 : 190);

        y += 58;
    }
}

static void drawSettings() {
    const char* labels[] = {
        "PARALLAX DEPTH",
        "SMOOTHING",
        "TILT SENSITIVITY",
        "PLAYBACK SPEED",
        "BRIGHTNESS",
        "CONTRAST",
        "SATURATION",
        "LOOP MODE",
        "NEON VIGNETTE",
        "SCANLINES",
        "BLUR",
        "HUD"
    };

    float values[] = {
        settings.depth,
        settings.smoothing,
        settings.sensitivity,
        settings.speed / 2.0f,
        settings.brightness / 2.0f,
        settings.contrast / 2.0f,
        settings.saturation / 2.0f,
        settings.loop / 2.0f,
        settings.vignette ? 1.0f : 0.0f,
        settings.scanlines ? 1.0f : 0.0f,
        settings.blur ? 1.0f : 0.0f,
        settings.hud ? 1.0f : 0.0f
    };

    for (int i = 0; i < 12; ++i) {
        int y = 245 + i * 55;

        if (i == selectedSlider)
            fill(90, y - 8, 1100, 42, 0, 65, 85);

        text(labels[i], 115, y, 2, 210, 230, 240);

        fill(620, y, 400, 12, 35, 45, 55);
        fill(620, y, (int)(400 * values[i]),
             12, 0, 190, 225);

        outline(620 + (int)(400 * values[i]) - 5,
                y - 5, 10, 22, 100, 230, 255);
    }

    text("LEFT / RIGHT TO CHANGE",
         115, 940, 2, 0, 190, 220);
}

static void renderUI() {
    fill(0, 0, SW, SH, 10, 10, 15);

    text("AETHER", 80, 45, 6, 0, 210, 255);
    text("LIVE WALLPAPER MANAGER", 500, 76,
         2, 130, 160, 180);

    drawTabs();

    drawPanel(75, 215, 650, 760);
    drawPanel(755, 215, 1090, 760);

    if (activeTab == TAB_PRELOADED) {
        for (int i = 0; i < 4; ++i) {
            int y = 255 + i * 95;

            if (selected == i)
                fill(90, y - 12, 600, 75, 0, 75, 95);

            text(themes[i], 110, y, 2,
                 selected == i ? 0 : 180,
                 selected == i ? 230 : 190,
                 selected == i ? 255 : 205);
        }

        drawWallpaper(780, 245, 1040, 650, selectedTheme);
        text(themes[selectedTheme], 800, 920,
             2, 0, 210, 255);
    }
    else if (activeTab == TAB_LIBRARY ||
             activeTab == TAB_IMPORT) {
        text(currentDirectory, 100, 235,
             1, 0, 180, 220);

        drawFileList();

        if (imagePreview) {
            SDL_Rect dest{780, 270, 1000, 570};
            SDL_RenderCopy(renderer, imagePreview, nullptr, &dest);
        } else {
            drawWallpaper(780, 270, 1000, 570,
                          selectedTheme);
        }

        text("X: IMPORT / OPEN",
             790, 890, 2, 0, 220, 255);
    }
    else {
        drawSettings();
        drawWallpaper(1250, 270, 550, 450, selectedTheme);
    }

    fill(75, 995, 1740, 55, 15, 20, 28);
    text(status.substr(0, 90), 95, 1015,
         2, 0, 205, 225);

    text("L1/R1 TABS   X SELECT   TRIANGLE SETTINGS   O BACK",
         760, 1015, 1, 180, 190, 205);
}

static void changeTab(int direction) {
    int next = (int)activeTab + direction;

    if (next < 0) next = 3;
    if (next > 3) next = 0;

    activeTab = (Tab)next;
    selected = 0;

    if (imagePreview) {
        SDL_DestroyTexture(imagePreview);
        imagePreview = nullptr;
    }

    if (activeTab == TAB_LIBRARY) {
        currentDirectory = WALL_DIR;
        refreshDirectory();
    }

    if (activeTab == TAB_IMPORT) {
        currentDirectory = "/mnt/usb0";
        refreshDirectory();
    }
}

static void updatePreviewTexture() {
    if (imagePreview) {
        SDL_DestroyTexture(imagePreview);
        imagePreview = nullptr;
    }

    if ((activeTab == TAB_LIBRARY ||
         activeTab == TAB_IMPORT) &&
        selected >= 0 &&
        selected < (int)entries.size() &&
        !entries[selected].directory) {

        std::string p = entries[selected].path;
        std::string ext = p.substr(p.find_last_of('.') + 1);

        std::transform(ext.begin(), ext.end(),
                       ext.begin(), ::tolower);

        if (ext == "png" || ext == "jpg" || ext == "jpeg")
            imagePreview = IMG_LoadTexture(renderer, p.c_str());
    }
}

static void adjustSetting(int direction) {
    float step = 0.05f;

    switch (selectedSlider) {
        case 0:
            settings.depth = std::clamp(
                settings.depth + direction * step, 0.0f, 1.0f);
            break;
        case 1:
            settings.smoothing = std::clamp(
                settings.smoothing + direction * step, 0.0f, 1.0f);
            break;
        case 2:
            settings.sensitivity = std::clamp(
                settings.sensitivity + direction * step, 0.0f, 1.0f);
            break;
        case 3:
            settings.speed = std::clamp(
                settings.speed + direction * 0.05f, 0.25f, 2.0f);
            break;
        case 4:
            settings.brightness = std::clamp(
                settings.brightness + direction * 0.05f, 0.0f, 2.0f);
            break;
        case 5:
            settings.contrast = std::clamp(
                settings.contrast + direction * 0.05f, 0.0f, 2.0f);
            break;
        case 6:
            settings.saturation = std::clamp(
                settings.saturation + direction * 0.05f, 0.0f, 2.0f);
            break;
        case 7:
            settings.loop = (settings.loop + direction + 3) % 3;
            break;
        case 8: settings.vignette = !settings.vignette; break;
        case 9: settings.scanlines = !settings.scanlines; break;
        case 10: settings.blur = !settings.blur; break;
        case 11: settings.hud = !settings.hud; break;
    }

    saveSettings();
}

static void activate() {
    if (activeTab == TAB_PRELOADED) {
        if (selected >= 0 && selected < 4) {
            selectedTheme = selected;
            status = "PREVIEW SELECTED - APPLY REQUESTED";

            installAndLoadPlugin();
        }
    }
    else if (activeTab == TAB_LIBRARY) {
        if (selected >= 0 && selected < (int)entries.size()) {
            if (entries[selected].directory) {
                currentDirectory = entries[selected].path;
                refreshDirectory();
            } else {
                status = "LIBRARY ITEM SELECTED";
                updatePreviewTexture();
            }
        }
    }
    else if (activeTab == TAB_IMPORT) {
        importSelected();
        updatePreviewTexture();
    }
}

static void handleButton(int button) {
    switch (button) {
        case 0:
            activate();
            break;

        case 1:
            if (activeTab == TAB_IMPORT ||
                activeTab == TAB_LIBRARY) {
                size_t pos = currentDirectory.find_last_of('/');
                if (pos != std::string::npos && pos > 0) {
                    currentDirectory =
                        currentDirectory.substr(0, pos);
                    refreshDirectory();
                }
            }
            break;

        case 2:
            if (activeTab == TAB_IMPORT) {
                currentDirectory = "/mnt/usb1";
                refreshDirectory();
                status = "USB1 SELECTED";
            }
            break;

        case 3:
            changeTab(1);
            break;

        case 4:
            changeTab(-1);
            break;

        case 5:
            changeTab(1);
            break;

        case 13:
            if (activeTab == TAB_SETTINGS)
                selectedSlider = (selectedSlider + 11) % 12;
            else
                selected = std::max(0, selected - 1);
            break;

        case 14:
            if (activeTab == TAB_SETTINGS)
                selectedSlider = (selectedSlider + 1) % 12;
            else
                selected = std::min(
                    (int)entries.size() - 1, selected + 1);
            break;

        case 15:
            if (activeTab == TAB_SETTINGS)
                adjustSetting(-1);
            else if (activeTab == TAB_PRELOADED)
                selectedTheme = (selectedTheme + 3) % 4;
            break;

        case 16:
            if (activeTab == TAB_SETTINGS)
                adjustSetting(1);
            else if (activeTab == TAB_PRELOADED)
                selectedTheme = (selectedTheme + 1) % 4;
            break;

        case 17:
            installAndLoadPlugin();
            break;
    }

    if (activeTab == TAB_PRELOADED)
        selected = selectedTheme;

    updatePreviewTexture();
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);

    makeDirectories();
    loadSettings();

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK) != 0)
        return 1;

    IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG);

    window = SDL_CreateWindow(
        "AETHER",
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
        SW, SH,
        SDL_WINDOW_FULLSCREEN
    );

    if (!window) return 2;

    renderer = SDL_CreateRenderer(
        window, -1,
        SDL_RENDERER_ACCELERATED |
        SDL_RENDERER_PRESENTVSYNC
    );

    if (!renderer) {
        renderer = SDL_CreateRenderer(
            window, -1, SDL_RENDERER_SOFTWARE
        );
    }

    if (!renderer) return 3;

    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);

    if (SDL_NumJoysticks() > 0)
        joystick = SDL_JoystickOpen(0);

    refreshDirectory();

    bool running = true;
    Uint32 lastTick = SDL_GetTicks();

    while (running) {
        SDL_Event event;

        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT)
                running = false;

            if (event.type == SDL_JOYBUTTONDOWN)
                handleButton(event.jbutton.button);

            if (event.type == SDL_JOYAXISMOTION) {
                if (event.jaxis.axis == 0)
                    stickX = event.jaxis.value / 32767.0f;

                if (event.jaxis.axis == 1)
                    stickY = event.jaxis.value / 32767.0f;
            }

            if (event.type == SDL_KEYDOWN) {
                switch (event.key.keysym.sym) {
                    case SDLK_ESCAPE:
                        running = false;
                        break;
                    case SDLK_LEFT:
                        handleButton(15);
                        break;
                    case SDLK_RIGHT:
                        handleButton(16);
                        break;
                    case SDLK_UP:
                        handleButton(13);
                        break;
                    case SDLK_DOWN:
                        handleButton(14);
                        break;
                    case SDLK_RETURN:
                        handleButton(0);
                        break;
                    case SDLK_TAB:
                        changeTab(1);
                        break;
                    case SDLK_BACKSPACE:
                        handleButton(1);
                        break;
                }
            }
        }

        Uint32 now = SDL_GetTicks();
        float dt = (now - lastTick) / 1000.0f;
        lastTick = now;

        animationTime += dt * settings.speed;

        if (activeTab == TAB_PRELOADED)
            selected = selectedTheme;

        color(10, 10, 15);
        SDL_RenderClear(renderer);

        renderUI();

        SDL_RenderPresent(renderer);

        SDL_Delay(1);
    }

    saveSettings();

    if (imagePreview)
        SDL_DestroyTexture(imagePreview);

    if (joystick)
        SDL_JoystickClose(joystick);

    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);

    IMG_Quit();
    SDL_Quit();

    return 0;
}
