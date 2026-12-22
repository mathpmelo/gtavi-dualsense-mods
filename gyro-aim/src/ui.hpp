#pragma once
#include "hardware.hpp"
#include "settings.hpp"
#include <vise.h>
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <vector>
namespace gyro {
enum class Action { changed, calibrate, defaults, closed, setup, setup_next, setup_cancel };
struct Readout {
    std::string headline;
    bool good = false, aiming = false;
    float sideways = 0, vertical = 0, trigger = 0; // degrees a second, 0..1
    std::vector<std::string> details;
    std::string prompt; // Quick Setup is asking for something
    float progress = 0;
};
// Two ways in: the pause menu entry and F3, which opens the same menu at the side while the game
// keeps running, so settings can be tried while aiming. Controller and keyboard work in both.
class Ui {
    const vise_host_api_v1* host = nullptr;
    vise_handle_t pause{}, hud{}, key{};
    std::atomic<bool> page{false}, live{false}, awaiting_release{false};
    bool leaving = false; // B was pressed on the pause page
    std::atomic<unsigned> keys{0}, pressed{0};
    unsigned previous = 0;
    uint64_t repeat_at = 0, held_since = 0, closing_until = 0, leaving_until = 0;
    uint64_t pad_read_at = 0;
    std::atomic<unsigned> commands_logged{0}, refused_logged{0};
    unsigned closing = 0; // buttons still down from the press that closed the menu
    std::mutex mutex;
    Settings display;
    Readout readout;
    int tab = 0, selected = 0;
    struct Fonts { float size = 0; uint32_t title = 0, body = 0, bold = 0, small = 0; int loads = 0; } fonts;
    static int32_t VISE_CALL select(void*, vise_handle_t);
    static int32_t VISE_CALL command(void*, vise_handle_t, const vise_pause_command_v1*);
    static void VISE_CALL draw(void*, const vise_draw_api_v1*);
    static void VISE_CALL keyboard(void*, uint32_t, int32_t, uint32_t);
    void close();
    void hand_back(unsigned current, uint64_t now);
    void note(const std::string&);
public:
    // Is the game's pause menu on screen? VISE does not check that before it calls select.
    bool (*in_pause_menu)() = nullptr;
    void force_close();
    ~Ui() { stop(); }
    std::string start(const vise_host_api_v1*); // what is available, for the log
    void stop();
    bool paused_page() const { return page.load(); }
    bool open() const { return page || live; }
    // Also true until the button that closed the menu has been let go.
    bool owns_buttons() const;
    void tick(const Controls&, Settings&, Readout, const std::function<void(Action)>& action);
};
}
