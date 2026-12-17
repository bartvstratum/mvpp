// SPDX-FileCopyrightText: 2026 Wageningen University & Research
// SPDX-FileContributor: Bart van Stratum
// SPDX-License-Identifier: Apache-2.0

#include <SDL3/SDL.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "app.h"
#include "config.h"
#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"
#include "implot.h"

#ifndef MVPP_VERSION
#define MVPP_VERSION "dev"
#endif

namespace {

void usage()
{
    std::printf(
        "Usage: mvpp [options] [file ...]\n\n"
        "MicroHH output viewer. Pass several nested-domain cross files\n"
        "(e.g. thl.xy.cross.*.nc) to overlay them in one figure.\n\n"
        "Options:\n"
        "  --renderer NAME   SDL renderer (software, opengl, vulkan, ...). Default: software\n"
        "                    over ssh, else the fastest available.\n"
        "  --font-size PX    UI font size (default 15)\n"
        "  -h, --help        Show this help\n"
        "  --version         Show the version\n");
}

// FNV-1a over the draw data, to skip presenting frames identical to the last one
// (saves a lot of bandwidth over ssh -X).
uint64_t hash_draw_data(const ImDrawData* dd, uint64_t seed)
{
    uint64_t h = 1469598103934665603ull ^ seed;
    auto mix = [&h](const void* p, size_t n) {
        const auto* b = static_cast<const unsigned char*>(p);
        for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ull;
    };
    mix(&dd->DisplaySize, sizeof(dd->DisplaySize));
    mix(&dd->FramebufferScale, sizeof(dd->FramebufferScale));
    for (const ImDrawList* cl : dd->CmdLists) {
        mix(cl->VtxBuffer.Data, size_t(cl->VtxBuffer.Size) * sizeof(ImDrawVert));
        mix(cl->IdxBuffer.Data, size_t(cl->IdxBuffer.Size) * sizeof(ImDrawIdx));
        for (const ImDrawCmd& c : cl->CmdBuffer) {
            const ImTextureID tid = c.GetTexID();
            mix(&c.ClipRect, sizeof(c.ClipRect));
            mix(&tid, sizeof(tid));
            mix(&c.ElemCount, sizeof(c.ElemCount));
            mix(&c.IdxOffset, sizeof(c.IdxOffset));
            mix(&c.VtxOffset, sizeof(c.VtxOffset));
        }
    }
    return h;
}

}  // namespace

int main(int argc, char** argv)
{
    std::vector<std::string> files;
    std::string renderer_name;
    float font_size = 15;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "-h" || a == "--help") {
            usage();
            return 0;
        }
        if (a == "--version") {
            std::printf("mvpp %s\n", MVPP_VERSION);
            return 0;
        }
        if (a == "--renderer" && i + 1 < argc)
            renderer_name = argv[++i];
        else if (a == "--font-size" && i + 1 < argc)
            font_size = float(std::atof(argv[++i]));
        else if (a.size() > 1 && a[0] == '-') {
            std::fprintf(stderr, "mvpp: unknown option %s\n", a.c_str());
            usage();
            return 1;
        }
        else
            files.push_back(a);
    }

    SDL_SetAppMetadata("mvpp", MVPP_VERSION, "mvpp");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "mvpp: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    float scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    if (scale <= 0) scale = 1;

    SDL_Window* window = SDL_CreateWindow("mvpp", int(1250 * scale), int(850 * scale),
                                          SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!window) {
        std::fprintf(stderr, "mvpp: can't create window: %s\n", SDL_GetError());
        return 1;
    }

    // Over ssh -X a GPU renderer goes through indirect GLX, which is slow or broken.
    const bool ssh = std::getenv("SSH_CONNECTION") || std::getenv("SSH_CLIENT") || std::getenv("SSH_TTY");
    if (renderer_name.empty() && ssh) renderer_name = "software";
    SDL_Renderer* renderer = SDL_CreateRenderer(window, renderer_name.empty() ? nullptr : renderer_name.c_str());
    if (!renderer && !renderer_name.empty()) {
        std::fprintf(stderr, "mvpp: renderer '%s' failed (%s), using the default\n", renderer_name.c_str(),
                     SDL_GetError());
        renderer = SDL_CreateRenderer(window, nullptr);
    }
    if (!renderer) {
        std::fprintf(stderr, "mvpp: can't create renderer: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderVSync(renderer, 1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImPlot::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    ImGui::StyleColorsLight();
    ImPlot::StyleColorsLight();
    ImGuiStyle& style = ImGui::GetStyle();
    style.ScaleAllSizes(scale);
    style.FontScaleDpi = scale;
    style.FrameRounding = 2;

    static const char* fonts[] = {
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
    };
    bool font_ok = false;
    for (const char* f : fonts)
        if (SDL_GetPathInfo(f, nullptr) && io.Fonts->AddFontFromFileTTF(f, font_size)) {
            font_ok = true;
            break;
        }
    if (!font_ok) {
        ImFontConfig cfg;
        cfg.SizePixels = font_size;
        io.Fonts->AddFontDefault(&cfg);
    }

    // Left button: pan, click to inspect. Right: box zoom, double-click to fit.
    ImPlot::GetInputMap().Fit = ImGuiMouseButton_Right;

    ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer3_Init(renderer);

    const Uint32 wake_event = SDL_RegisterEvents(1);
    auto wake = [wake_event] {
        SDL_Event e;
        SDL_zero(e);
        e.type = wake_event;
        SDL_PushEvent(&e);
    };

    int rc = 0;
    {
        App app(window, renderer, load_config(), wake);
        if (!files.empty()) app.open_files(files);

        // Event driven: nothing is drawn while idle. After any event a few
        // frames are run so ImGui can settle (hover, popups, ...).
        int frames_left = 3;
        uint64_t last_hash = 0;
        bool force_present = true;
        bool quit = false;
        while (!quit && !app.quit_requested()) {
            if (frames_left <= 0) {
                if (app.playing()) {
                    const Uint64 ns = app.ns_until_next_step();
                    if (ns > 0) SDL_WaitEventTimeout(nullptr, Sint32(std::min<Uint64>(ns / 1000000 + 1, 1000)));
                }
                else
                    SDL_WaitEvent(nullptr);
                frames_left = 1;
            }
            SDL_Event e;
            while (SDL_PollEvent(&e)) {
                ImGui_ImplSDL3_ProcessEvent(&e);
                if (e.type == SDL_EVENT_QUIT) quit = true;
                if (e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && e.window.windowID == SDL_GetWindowID(window))
                    quit = true;
                if (e.type == SDL_EVENT_WINDOW_EXPOSED || e.type == SDL_EVENT_WINDOW_RESIZED ||
                    e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED)
                    force_present = true;
                frames_left = 3;
            }
            if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) {
                SDL_Delay(20);
                continue;
            }

            ImGui_ImplSDLRenderer3_NewFrame();
            ImGui_ImplSDL3_NewFrame();
            ImGui::NewFrame();
            app.draw();
            ImGui::Render();
            ImDrawData* dd = ImGui::GetDrawData();

            bool textures_pending = false;
            if (dd->Textures)
                for (ImTextureData* t : *dd->Textures)
                    if (t->Status != ImTextureStatus_OK) textures_pending = true;
            const uint64_t h = hash_draw_data(dd, app.generation());
            if (h != last_hash || force_present || textures_pending) {
                SDL_SetRenderScale(renderer, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
                SDL_SetRenderDrawColor(renderer, 240, 240, 240, 255);
                SDL_RenderClear(renderer);
                ImGui_ImplSDLRenderer3_RenderDrawData(dd, renderer);
                SDL_RenderPresent(renderer);
                last_hash = h;
                force_present = false;
            }
            --frames_left;
        }
    }

    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImPlot::DestroyContext();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return rc;
}
