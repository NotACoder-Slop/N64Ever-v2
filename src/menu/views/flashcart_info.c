#include "views.h"
#include "../sound.h"
#include "flashcart.h"


static inline const char *format_boolean_type (bool bool_value) {
    return bool_value ? "Supported" : "Unsupported";
}

static const char *format_cart_type () {
    return sm_flashcart()->name;
}

static const char *format_cart_version () {
    static char buffer[128];
    const sm_flashcart_t *cart = sm_flashcart();
    if (cart->describe) {
        cart->describe(buffer, sizeof(buffer));
    } else {
        buffer[0] = '\0';
    }
    return buffer;
}

static void process (menu_t *menu) {
    /* Both A and B exit this info popup. */
    if (menu->actions.back || menu->actions.enter) {
        sound_play_effect(SFX_EXIT);
        menu->next_mode = menu->load.load_return_mode ? menu->load.load_return_mode : MENU_MODE_BROWSER;
        menu->load.load_return_mode = 0;
    }
}

static void draw (menu_t *menu, surface_t *d) {
    rdpq_attach(d, NULL);

    /* Grid backdrop is standard for these popups (regardless of entry point). */
    view_games_grid_draw_background(menu, d);

    /* Compact popup instead of a full-screen panel. */
    ui_components_messagebox_draw(
        "Flashcart Information\n"
        "\n"
        "Type: %s\n"
        "Firmware: %s",
        format_cart_type(),
        format_cart_version()
    );

    rdpq_detach_show();
}


void view_flashcart_info_init (menu_t *menu) {
    // Nothing to initialize (yet)
}

void view_flashcart_info_display (menu_t *menu, surface_t *display) {
    process(menu);
    draw(menu, display);
}
