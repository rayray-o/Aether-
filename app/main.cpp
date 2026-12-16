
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
#include <ft2build.h>
#include FT_FREETYPE_H
#include <orbis/Sysmodule.h>
#include <GoldHEN.h>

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
static SDL_Texture* fontAtlasTexture = nullptr;
static FT_Library fontLibrary = nullptr;
static FT_Face fontFace = nullptr;

struct FontGlyph {
    SDL_Rect source { 0, 0, 0, 0 };
    int left = 0;
    int top = 0;
    int advance = 0;
};
static FontGlyph fontGlyphs[128];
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
    setColor(r, g, b, a);
    SDL_Rect outline { x, y, w, h };
    SDL_RenderDrawRect(renderer, &outline);
}

static void glassPanel(int x, int y, int w, int h, bool highlighted = false) {
    drawRoundFill(x + 4, y + 7, w, h, 22, 0, 0, 0, 105);
    drawRoundFill(x, y, w, h, 22, 224, 226, 232, 22);
    drawRoundFill(x + 2, y + 2, w - 4, h - 4, 20, 24, 25, 29, 105);
    drawRoundOutline(x, y, w, h, 18,
        highlighted ? 235 : 115,
        highlighted ? 235 : 118,
        highlighted ? 235 : 125,
        highlighted ? 185 : 105);
    drawLine(x + 24, y + 2, x + w - 24, y + 2,
        245, 245, 245, highlighted ? 105 : 58);
    if (highlighted) {
        fillRect(x + 18, y + 18, 3, h - 36, 245, 245, 245, 115);
    }
}

static void drawGlowRing(int cx, int cy, int radius, Uint8 alpha) {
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

// ============================================================
// SMOOTH INTER TYPEFACE
// ============================================================

static bool initializeFontAtlas() {
    writeStatus("FONT 00: MODULE_LOAD_START");

    const int fontModuleResult =
        sceSysmoduleLoadModule(ORBIS_SYSMODULE_FREETYPE_OL);

    if (fontModuleResult < 0) {
        writeStatus(
            "FONT ERROR: FREETYPE_MODULE_LOAD_FAILED: " +
            std::to_string(fontModuleResult)
        );
        return false;
    }

    writeStatus("FONT 01: MODULE_LOAD_OK");
    writeStatus("FONT 02: FT_INIT_START");

    const FT_Error initResult = FT_Init_FreeType(&fontLibrary);

    if (initResult != 0 || !fontLibrary) {
        writeStatus(
            "FONT ERROR: FT_INIT_FREETYPE_FAILED: " +
            std::to_string(initResult)
        );
        return false;
    }

    writeStatus("FONT 03: FT_INIT_OK");
    writeStatus("FONT 04: FT_NEW_FACE_START");

    // IMPORTANT:
    // FT_New_Face expects an FT_Library handle, not FT_Library*.
    // Passing &fontLibrary passes the address of the handle variable and
    // can crash inside FreeType while opening the font.
    const FT_Error faceResult = FT_New_Face(
        fontLibrary,
        "/app0/assets/Inter-Regular.otf",
        0,
        &fontFace
    );

    if (faceResult != 0 || !fontFace) {
        writeStatus(
            "FONT ERROR: FT_NEW_FACE_FAILED: " +
            std::to_string(faceResult)
        );
        return false;
    }

    writeStatus("FONT 05: FT_NEW_FACE_OK");
    writeStatus("FONT 06: PIXEL_SIZE_START");

    const FT_Error pixelSizeResult = FT_Set_Pixel_Sizes(fontFace, 0, 48);

    if (pixelSizeResult != 0) {
        writeStatus(
            "FONT ERROR: FT_SET_PIXEL_SIZES_FAILED: " +
            std::to_string(pixelSizeResult)
        );
        return false;
    }

    writeStatus("FONT 07: PIXEL_SIZE_OK");

    constexpr int atlasWidth = 1024;
    constexpr int atlasHeight = 384;
    constexpr int cellWidth = 64;
    constexpr int cellHeight = 64;
    constexpr int columns = 16;

    writeStatus("FONT 08: ATLAS_SURFACE_CREATE_START");

    SDL_Surface* atlas = SDL_CreateRGBSurfaceWithFormat(
        0, atlasWidth, atlasHeight, 32, SDL_PIXELFORMAT_RGBA32
    );

    if (!atlas) {
        writeStatus(
            std::string("FONT ERROR: ATLAS_SURFACE_FAILED: ") +
            SDL_GetError()
        );
        return false;
    }

    const Uint32 transparent = SDL_MapRGBA(
        atlas->format, 255, 255, 255, 0
    );

    if (SDL_FillRect(atlas, nullptr, transparent) != 0) {
        const std::string error = SDL_GetError();
        SDL_FreeSurface(atlas);
        writeStatus("FONT ERROR: ATLAS_CLEAR_FAILED: " + error);
        return false;
    }

    writeStatus("FONT 09: ATLAS_SURFACE_READY");

    if (SDL_LockSurface(atlas) != 0) {
        const std::string error = SDL_GetError();
        SDL_FreeSurface(atlas);
        writeStatus("FONT ERROR: ATLAS_LOCK_FAILED: " + error);
        return false;
    }

    writeStatus("FONT 10: GLYPH_LOOP_START");

    int renderedGlyphs = 0;

    for (int character = 32; character <= 126; ++character) {
        const std::string glyphTag = "FONT GLYPH " + std::to_string(character) + ": ";
        writeStatus(glyphTag + "LOAD_START");

        writeStatus(glyphTag + "CHAR_INDEX_START");
        const FT_UInt glyphIndex = FT_Get_Char_Index(
            fontFace,
            static_cast<FT_ULong>(character)
        );
        writeStatus(
            glyphTag + "CHAR_INDEX_OK_" + std::to_string(glyphIndex)
        );

        writeStatus(glyphTag + "LOAD_GLYPH_START");
        const FT_Error loadResult = FT_Load_Glyph(
            fontFace,
            glyphIndex,
            FT_LOAD_DEFAULT | FT_LOAD_TARGET_NORMAL
        );

        if (loadResult != 0) {
            writeStatus(
                glyphTag + "LOAD_GLYPH_FAILED_" +
                std::to_string(loadResult)
            );
            continue;
        }
        writeStatus(glyphTag + "LOAD_GLYPH_OK");

        if (!fontFace->glyph) {
            writeStatus(glyphTag + "ERROR_NULL_GLYPH_SLOT");
            continue;
        }

        writeStatus(glyphTag + "RENDER_START");
        const FT_Error renderResult = FT_Render_Glyph(
            fontFace->glyph,
            FT_RENDER_MODE_NORMAL
        );

        if (renderResult != 0) {
            writeStatus(
                glyphTag + "RENDER_FAILED_" +
                std::to_string(renderResult)
            );
            continue;
        }
        writeStatus(glyphTag + "RENDER_OK");

        const FT_GlyphSlot glyph = fontFace->glyph;
        if (!glyph) {
            writeStatus(glyphTag + "ERROR_NULL_GLYPH_SLOT");
            continue;
        }

        const int index = character - 32;
        const int cellX = (index % columns) * cellWidth;
        const int cellY = (index / columns) * cellHeight;
        FontGlyph& output = fontGlyphs[character];

        const FT_Bitmap& bitmap = glyph->bitmap;
        output.source = SDL_Rect {
            cellX, cellY,
            static_cast<int>(bitmap.width),
            static_cast<int>(bitmap.rows)
        };
        output.left = glyph->bitmap_left;
        output.top = glyph->bitmap_top;
        output.advance = static_cast<int>(glyph->advance.x >> 6);

        writeStatus(
            glyphTag + "BITMAP_" + std::to_string(bitmap.width) + "x" +
            std::to_string(bitmap.rows) + "_MODE_" +
            std::to_string(bitmap.pixel_mode) + "_PITCH_" +
            std::to_string(bitmap.pitch)
        );

        if (bitmap.width == 0 || bitmap.rows == 0) {
            ++renderedGlyphs;
            writeStatus(glyphTag + "EMPTY_BITMAP_OK");
            continue;
        }

        if (!bitmap.buffer ||
            bitmap.width > static_cast<unsigned int>(cellWidth) ||
            bitmap.rows > static_cast<unsigned int>(cellHeight)) {
            output.source.w = 0;
            output.source.h = 0;
            writeStatus(glyphTag + "ERROR_INVALID_BITMAP_BUFFER_OR_SIZE");
            continue;
        }

        const int pitch = static_cast<int>(bitmap.pitch);
        const int absolutePitch = std::abs(pitch);
        unsigned int minimumRowBytes = 0;

        if (bitmap.pixel_mode == FT_PIXEL_MODE_MONO) {
            minimumRowBytes = (bitmap.width + 7U) / 8U;
        } else if (bitmap.pixel_mode == FT_PIXEL_MODE_GRAY) {
            minimumRowBytes = bitmap.width;
        } else {
            output.source.w = 0;
            output.source.h = 0;
            writeStatus(glyphTag + "ERROR_UNSUPPORTED_PIXEL_MODE");
            continue;
        }

        if (absolutePitch <= 0 ||
            static_cast<unsigned int>(absolutePitch) < minimumRowBytes) {
            output.source.w = 0;
            output.source.h = 0;
            writeStatus(glyphTag + "ERROR_INVALID_PITCH");
            continue;
        }

        writeStatus(glyphTag + "COPY_START");
        bool copyCompleted = true;

        for (unsigned int row = 0; row < bitmap.rows; ++row) {
            const unsigned int sourceRow = pitch >= 0
                ? row
                : bitmap.rows - 1U - row;

            const unsigned char* source = bitmap.buffer +
                static_cast<size_t>(sourceRow) *
                static_cast<size_t>(absolutePitch);

            Uint32* destination = reinterpret_cast<Uint32*>(
                static_cast<Uint8*>(atlas->pixels) +
                (cellY + static_cast<int>(row)) * atlas->pitch
            );

            for (unsigned int column = 0; column < bitmap.width; ++column) {
                Uint8 alpha = 0;

                if (bitmap.pixel_mode == FT_PIXEL_MODE_MONO) {
                    alpha = (source[column / 8U] &
                        (0x80U >> (column % 8U))) ? 255 : 0;
                } else {
                    alpha = source[column];
                    if (bitmap.num_grays > 1 && bitmap.num_grays != 256) {
                        alpha = static_cast<Uint8>(
                            (static_cast<unsigned int>(alpha) * 255U) /
                            (bitmap.num_grays - 1U)
                        );
                    }
                }

                destination[cellX + static_cast<int>(column)] =
                    SDL_MapRGBA(atlas->format, 255, 255, 255, alpha);
            }

            if (row == 0 || row + 1 == bitmap.rows) {
                writeStatus(glyphTag + "ROW_" + std::to_string(row) + "_OK");
            }
        }

        if (!copyCompleted) {
            output.source.w = 0;
            output.source.h = 0;
            writeStatus(glyphTag + "ERROR_COPY_INCOMPLETE");
            continue;
        }

        ++renderedGlyphs;
        writeStatus(glyphTag + "COPY_COMPLETE");
    }

    SDL_UnlockSurface(atlas);

    writeStatus(
        "FONT 12: GLYPH_LOOP_COMPLETE_" +
        std::to_string(renderedGlyphs)
    );

    if (renderedGlyphs == 0) {
        SDL_FreeSurface(atlas);
        writeStatus("FONT ERROR: NO_GLYPHS_RENDERED");
        return false;
    }

    writeStatus("FONT 13: TEXTURE_CREATE_START");

    fontAtlasTexture = SDL_CreateTextureFromSurface(renderer, atlas);
    SDL_FreeSurface(atlas);

    if (!fontAtlasTexture) {
        writeStatus(
            std::string("FONT ERROR: TEXTURE_CREATE_FAILED: ") +
            SDL_GetError()
        );
        return false;
    }

    writeStatus("FONT 14: TEXTURE_CREATED");

    if (SDL_SetTextureBlendMode(
            fontAtlasTexture,
            SDL_BLENDMODE_BLEND
        ) != 0) {

        const std::string error = SDL_GetError();
        SDL_DestroyTexture(fontAtlasTexture);
        fontAtlasTexture = nullptr;

        writeStatus("FONT ERROR: TEXTURE_BLEND_FAILED: " + error);
        return false;
    }

    writeStatus("FONT 15: INITIALIZATION_COMPLETE");
    return true;
}

static void shutdownFontAtlas() {
    if (fontAtlasTexture) {
        SDL_DestroyTexture(fontAtlasTexture);
        fontAtlasTexture = nullptr;
    }
    if (fontFace) {
        FT_Done_Face(fontFace);
        fontFace = nullptr;
    }
    if (fontLibrary) {
        FT_Done_FreeType(fontLibrary);
        fontLibrary = nullptr;
    }
}

static void drawText(int x, int y, const std::string& value,
                     Uint8 r = 225, Uint8 g = 226, Uint8 b = 230,
                     Uint8 a = 255, int scale = 2, int maxChars = 120) {
    if (!renderer || !fontAtlasTexture) return;

    float factor = 0.36f;
    if (scale == 2) factor = 0.50f;
    else if (scale == 3) factor = 0.72f;
    else if (scale >= 4) factor = 0.90f;

    SDL_SetTextureColorMod(fontAtlasTexture, r, g, b);
    SDL_SetTextureAlphaMod(fontAtlasTexture, a);

    float penX = static_cast<float>(x);
    const float baseline = static_cast<float>(y) + 43.0f * factor;
    const int limit = std::min(static_cast<int>(value.size()), maxChars);

    for (int i = 0; i < limit; ++i) {
        const unsigned char character = static_cast<unsigned char>(value[static_cast<size_t>(i)]);
        if (character < 32 || character > 126) {
            penX += 12.0f * factor;
            continue;
        }

        const FontGlyph& glyph = fontGlyphs[character];
        if (glyph.source.w > 0 && glyph.source.h > 0) {
            SDL_Rect destination {
                static_cast<int>(penX + glyph.left * factor),
                static_cast<int>(baseline - glyph.top * factor),
                std::max(1, static_cast<int>(glyph.source.w * factor)),
                std::max(1, static_cast<int>(glyph.source.h * factor))
            };
            SDL_RenderCopy(renderer, fontAtlasTexture, &glyph.source, &destination);
        }

        penX += std::max(1, glyph.advance) * factor;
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
    fillRect(0, 0, UI_W, UI_H, 5, 6, 8, 255);

    for (int i = 0; i < 28; ++i) {
        const int x = 250 + i * 39;
        const int wave = static_cast<int>((ticks / 90 + i * 13) % 34);
        const Uint8 alpha = static_cast<Uint8>(5 + (wave < 17 ? wave : 34 - wave));
        fillRect(x, 0, 18, UI_H, 205, 208, 216, alpha);
    }

    fillRect(246, 0, 1034, 1, 255, 255, 255, 38);
    fillRect(246, UI_H - 1, 1034, 1, 255, 255, 255, 24);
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
}

static void drawTopBar(const std::string& section) {
    drawText(280, 31, section, 239, 240, 243, 255, 2, 48);
    drawText(280, 61, "CONTROL CENTER  /  PLAYSTATION 4", 116, 119, 126, 255, 1, 54);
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
    drawText(978, 133, "LIBRARY OVERVIEW", 222, 224, 229, 255, 1, 28);
    drawLine(977, 160, 1214, 160, 210, 213, 220, 45);
    drawText(978, 184, "WALLPAPER FILES", 118, 121, 128, 255, 1, 22);
    drawText(978, 207, std::to_string(entries.size()) + " ITEMS",
        238, 239, 243, 255, 2, 24);
    drawText(978, 250, "ACTIVE STORAGE", 118, 121, 128, 255, 1, 22);
    drawText(978, 273, fitText(importRoot, 18),
        218, 220, 225, 255, 1, 24);
    drawText(978, 318, "PLUGIN STATUS", 118, 121, 128, 255, 1, 22);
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
    drawText(978, 480, "YOUR DISPLAY.", 235, 236, 240, 255, 2, 24);
    drawText(978, 515, "YOUR WALLPAPER.", 150, 153, 160, 255, 1, 26);
    drawText(978, 550, "YOUR SETTINGS.", 150, 153, 160, 255, 1, 26);
}

static void drawInterface() {
    if (!renderer || !window) return;
    const Uint32 ticks = SDL_GetTicks();
    drawBackdrop(ticks);
    drawSidebar();

    if (browserOpen) drawBrowser(ticks);
    else if (settingsOpen) drawSettings();
    else drawHome(ticks);

    SDL_RenderPresent(renderer);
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

static void handleRawJoystickButton(Uint8 button) {
    lastRawButton = static_cast<int>(button);
    lastInputMessage = "RAW BUTTON " + std::to_string(button);
    switch (button) {
        case 1: handleControllerButton(SDL_CONTROLLER_BUTTON_A); break;
        case 2: handleControllerButton(SDL_CONTROLLER_BUTTON_B); break;
        case 0: handleControllerButton(SDL_CONTROLLER_BUTTON_X); break;
        case 3: handleControllerButton(SDL_CONTROLLER_BUTTON_Y); break;
        case 9: handleControllerButton(SDL_CONTROLLER_BUTTON_START); break;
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
            lastInputMessage = "BUTTON INPUT";
            setStatus("CONTROLLER CONNECTED: " + controllerName);
            return true;
        }
    }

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
    writeStatus("BOOT 01: SDL_INIT_START");

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER) != 0) {
        writeStatus(std::string("SDL INIT FAILED: ") + SDL_GetError());
        return false;
    }

    writeStatus("BOOT 02: SDL_INIT_OK");

    SDL_JoystickEventState(SDL_ENABLE);
    SDL_GameControllerEventState(SDL_ENABLE);

    writeStatus("BOOT 03: WINDOW_CREATE_START");
    window = SDL_CreateWindow("AETHER", 0, 0, 1920, 1080, 0);

    if (!window) {
        writeStatus(std::string("SDL WINDOW FAILED: ") + SDL_GetError());
        return false;
    }

    fullscreenActive = true;
    writeStatus("BOOT 04: WINDOW_CREATED");

    renderer = SDL_CreateRenderer(
        window, 0,
        SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC
    );

    if (!renderer) {
        const std::string firstRendererError = SDL_GetError();
        SDL_ClearError();
        renderer = SDL_CreateRenderer(window, 0, SDL_RENDERER_ACCELERATED);

        if (!renderer) {
            writeStatus(
                "GPU RENDERER FAILED: " + firstRendererError +
                " / " + SDL_GetError()
            );
            return false;
        }
    }

    writeStatus("BOOT 05: GPU_RENDERER_CREATED");

    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    if (SDL_RenderSetLogicalSize(renderer, UI_W, UI_H) != 0) {
        SDL_Log("AETHER: logical scaling unavailable: %s", SDL_GetError());
    }

    writeStatus("BOOT 06: FONT_INITIALIZATION_START");

    if (!initializeFontAtlas()) {
        SDL_Log("AETHER: font initialization failed; continuing without text");
        writeStatus("BOOT 07: FONT_INITIALIZATION_FAILED_CONTINUING");
    } else {
        writeStatus("BOOT 07: FONT_INITIALIZATION_OK");
    }

    connectedJoystickCount = SDL_NumJoysticks();
    for (int i = 0; i < connectedJoystickCount; ++i) {
        if (openControllerDevice(i)) break;
    }

    if (!controllerConnected) {
        setStatus("AETHER READY - CONNECT CONTROLLER");
    }

    writeStatus("BOOT 08: SDL_STARTUP_COMPLETE");
    return true;
}

// ============================================================
// MAIN LOOP
// ============================================================

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    ensureDirectories();
    writeStatus("BOOT 00: MAIN_ENTERED");
    loadSettings();

    if (!initializeSDL()) {
        closeController();
        shutdownFontAtlas();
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
    bool firstFramePresented = false;
    writeStatus("BOOT 09: MAIN_LOOP_ENTERED");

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

        if (!firstFramePresented) {
            firstFramePresented = true;
            writeStatus("BOOT 10: FIRST_FRAME_PRESENTED");
        }

        SDL_Delay(1);
        lastFrameTicks = SDL_GetTicks();
    }

    saveSettings();
    writeStatus("AETHER EXITED");
    closeController();
    shutdownFontAtlas();
    if (renderer) SDL_DestroyRenderer(renderer);
    if (window) SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
