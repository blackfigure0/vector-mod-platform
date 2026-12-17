#include "runtime_mod.hpp"

namespace vmod {

constexpr uint32_t styled_control_limit = 96;

bool same_styled_page(const MenuPage& page, const vmod_styled_menu_page& input, std::string_view title) {
    if (!page.styled || page.title != title || page.callback != input.callback
        || page.userdata != input.userdata || page.flags != input.flags || page.controls.size() != input.count) {
        return false;
    }
    for (size_t index = 0; index < page.controls.size(); ++index) {
        const auto& stored = page.controls[index];
        const auto& incoming = input.controls[index];
        if (stored.kind != incoming.kind || stored.action != incoming.action || stored.x != incoming.x
            || stored.y != incoming.y || stored.width != incoming.width || stored.height != incoming.height
            || stored.font_size != incoming.font_size || stored.artwork != incoming.artwork
            || stored.flags != incoming.flags || stored.rgba != incoming.rgba
            || stored.text != checked(incoming.text, 512)) {
            return false;
        }
    }
    return true;
}

vmod_status VMOD_CALL Runtime::Mod::add_button(void* context, vmod_string id, vmod_string label,
                                           vmod_callback callback, void* userdata, vmod_token* token) {
    return add_menu_button(context, id, label, callback, userdata, token, MenuScreen::main, 0);
}

vmod_status VMOD_CALL Runtime::Mod::add_options_button(void* context, vmod_string id, vmod_string label,
                                                    vmod_callback callback, void* userdata, vmod_token* token) {
    return add_menu_button(context, id, label, callback, userdata, token, MenuScreen::options, VMOD_CAP_OPTIONS_UI);
}

vmod_status VMOD_CALL Runtime::Mod::add_store_button(void* context, vmod_string id, vmod_string label,
                                                  vmod_callback callback, void* userdata, vmod_token* token) {
    return add_menu_button(context, id, label, callback, userdata, token, MenuScreen::store, VMOD_CAP_STORE_UI);
}

vmod_status Runtime::Mod::add_menu_button(void* context, vmod_string id, vmod_string label, vmod_callback callback,
                                       void* userdata, vmod_token* token, MenuScreen screen, uint64_t capability) {
    return call(context, [&](Mod& mod) -> vmod_status {
        if (capability && !(mod.runtime.capabilities_ & capability)) {
            return VMOD_NOT_SUPPORTED;
        }
        const auto identifier = checked(id, 96);
        const auto title = checked(label, 256);
        if (!local_id(identifier) || title.empty() || !callback) {
            return VMOD_INVALID_ARGUMENT;
        }
        Entry entry{};
        entry.owner = &mod;
        entry.kind = button;
        entry.value = static_cast<uint32_t>(screen);
        entry.id = identifier;
        entry.label = title;
        entry.callback = callback;
        entry.userdata = userdata;
        return mod.runtime.add(std::move(entry), token);
    });
}

vmod_status VMOD_CALL Runtime::Mod::register_menu_art(void* context, const vmod_menu_artwork* input, uint32_t* output) {
    return call(context, [&](Mod& mod) -> vmod_status {
        if (!(mod.runtime.capabilities_ & VMOD_CAP_MENU_LAYOUT)) return VMOD_NOT_SUPPORTED;
        if (!input || !output || !(input->width > 0 && input->width <= 2048)
            || !(input->height > 0 && input->height <= 2048)) return VMOD_INVALID_ARGUMENT;
        std::filesystem::path file;
        const auto status = resolve_resource(mod.config.resources, input->resource, file);
        if (status != VMOD_OK) return status;
        if (file.extension() != ".png") return VMOD_INVALID_ARGUMENT;
        std::ifstream stream(file, std::ios::binary | std::ios::ate);
        MenuPngHeader header{};
        const auto size = stream.tellg();
        if (size < static_cast<std::streamoff>(header.size())
            || size > static_cast<std::streamoff>(menu_png_size_limit)) return VMOD_INVALID_ARGUMENT;
        stream.seekg(0);
        if (!stream.read(reinterpret_cast<char*>(header.data()), header.size())) return VMOD_INVALID_ARGUMENT;
        const auto utf8 = file.u8string();
        const std::string_view path(reinterpret_cast<const char*>(utf8.data()), utf8.size());
        const auto existing = std::ranges::find_if(mod.artworks, [&](const auto& entry) {
            const auto& art = entry.second;
            return art.path == path && art.width == input->width && art.height == input->height && art.header == header;
        });
        if (existing != mod.artworks.end()) {
            *output = existing->first;
            return VMOD_OK;
        }
        if (!menu_png_matches(header, input->width, input->height)) return VMOD_INVALID_ARGUMENT;
        if (mod.artworks.size() >= 32) return VMOD_LIMIT;
        const auto id = mod.runtime.next_artwork_++;
        mod.artworks.emplace(id, Artwork{std::string(path), input->width, input->height, header});
        *output = id;
        return VMOD_OK;
    });
}

vmod_status VMOD_CALL Runtime::Mod::add_menu_entry(void* context, const vmod_menu_entry* input,
                                               vmod_callback callback, void* userdata, vmod_token* token) {
    return call(context, [&](Mod& mod) -> vmod_status {
        if (!(mod.runtime.capabilities_ & VMOD_CAP_MENU_LAYOUT)) return VMOD_NOT_SUPPORTED;
        if (!input || input->screen < VMOD_MENU_SCREEN_MAIN || input->screen > VMOD_MENU_SCREEN_OPTIONS
            || input->position > 5 || !callback || !token) return VMOD_INVALID_ARGUMENT;
        const auto id = checked(input->id, 96);
        const auto label = checked(input->label, 256);
        if (!local_id(id) || label.empty()) return VMOD_INVALID_ARGUMENT;
        Entry entry{};
        entry.owner = &mod;
        entry.kind = button;
        entry.value = input->screen - VMOD_MENU_SCREEN_MAIN;
        entry.id = id;
        entry.label = label;
        entry.position = input->position;
        entry.callback = callback;
        entry.userdata = userdata;
        if (input->artwork) {
            const auto art = mod.artworks.find(input->artwork);
            if (art == mod.artworks.end()) return VMOD_INVALID_ARGUMENT;
            entry.image = art->second.path;
            entry.image_width = art->second.width;
            entry.image_height = art->second.height;
        }
        return mod.runtime.add(std::move(entry), token);
    });
}

vmod_status VMOD_CALL Runtime::Mod::set_menu_input(void* context, uint32_t actions) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        if (!(runtime.capabilities_ & VMOD_CAP_MENU_LAYOUT)) return VMOD_NOT_SUPPORTED;
        if (actions & ~VMOD_INPUT_ALL_ACTIONS) return VMOD_INVALID_ARGUMENT;
        if (runtime.menu_input_owner_ && runtime.menu_input_owner_ != &mod) return VMOD_DUPLICATE;
        runtime.menu_input_owner_ = actions ? &mod : nullptr;
        runtime.menu_input_actions_ = actions;
        return VMOD_OK;
    });
}

vmod_status VMOD_CALL Runtime::Mod::show_menu_page(void* context, const vmod_menu_page* input) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        if (!(runtime.capabilities_ & VMOD_CAP_MENU_PAGE)) return VMOD_NOT_SUPPORTED;
        if (runtime.menu_owner_ && runtime.menu_owner_ != &mod) return VMOD_DUPLICATE;
        if (!input) {
            runtime.close_menu_page();
            return VMOD_OK;
        }
        if (!runtime.menu_available_) return VMOD_NOT_FOUND;
        constexpr uint32_t control_limit = 48;
        if (!input->callback || input->count > control_limit || (input->count && !input->controls)) {
            return VMOD_INVALID_ARGUMENT;
        }
        MenuPage page{std::string(checked(input->title, 256)), {}, input->callback, input->userdata};
        page.controls.reserve(input->count);
        for (uint32_t index = 0; index < input->count; ++index) {
            const auto& control = input->controls[index];
            const auto unit = [](float number) { return number >= 0.0f && number <= 1.0f; };
            if (control.kind > VMOD_MENU_EDIT || !unit(control.x) || !unit(control.y)
                || !unit(control.width) || control.width == 0.0f
                || (control.kind == VMOD_MENU_LABEL && control.action)
                || (control.kind != VMOD_MENU_LABEL && (!control.action || std::ranges::any_of(page.controls,
                    [&](const auto& other) { return other.action == control.action; })))) {
                return VMOD_INVALID_ARGUMENT;
            }
            page.controls.push_back({control.kind, control.action, std::string(checked(control.text, 512)),
                                     control.x, control.y, control.width});
        }
        if (runtime.menu_page_ != page) {
            runtime.menu_owner_ = &mod;
            runtime.menu_page_ = std::move(page);
            ++runtime.menu_revision_;
        }
        return VMOD_OK;
    });
}

vmod_status VMOD_CALL Runtime::Mod::show_styled_menu_page(void* context, const vmod_styled_menu_page* input) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        if (!(runtime.capabilities_ & VMOD_CAP_STYLED_MENU)) return VMOD_NOT_SUPPORTED;
        if (runtime.menu_owner_ && runtime.menu_owner_ != &mod) return VMOD_DUPLICATE;
        if (!input) {
            runtime.close_menu_page();
            return VMOD_OK;
        }
        if (!runtime.menu_available_) return VMOD_NOT_FOUND;
        constexpr auto style_mask = (1u << VMOD_MENU_PAGE_ID_SHIFT) - 1;
        if (!input->callback || input->count > styled_control_limit || (input->count && !input->controls)
            || (input->flags & style_mask & ~(VMOD_MENU_LEGACY_FRAME | VMOD_MENU_NO_BACK | VMOD_MENU_NAVIGATE
                | VMOD_MENU_CUSTOM_BACK | VMOD_MENU_MAIN_BACKGROUND | VMOD_MENU_COMMIT_EDIT_ON_CLICK))) return VMOD_INVALID_ARGUMENT;
        if ((input->flags & VMOD_MENU_COMMIT_EDIT_ON_CLICK)
            && !(runtime.capabilities_ & VMOD_CAP_MENU_EDIT_ON_CLICK)) return VMOD_NOT_SUPPORTED;
        const auto title = checked(input->title, 256);
        if (runtime.menu_page_ && same_styled_page(*runtime.menu_page_, *input, title)) return VMOD_OK;

        MenuPage page{std::string(title), {}, input->callback, input->userdata, input->flags, true};
        page.controls.reserve(input->count);
        std::array<uint32_t, styled_control_limit> actions;
        auto actions_end = actions.begin();
        for (uint32_t index = 0; index < input->count; ++index) {
            const auto& control = input->controls[index];
            const auto art = mod.artworks.find(control.artwork);
            if (control.kind > VMOD_MENU_EDIT || !(std::abs(control.x) <= 4) || !(std::abs(control.y) <= 4)
                || !(control.width > 0 && control.width <= 4) || !(control.height >= 0 && control.height <= 2048)
                || !(control.font_size >= 0 && control.font_size <= 256) || (control.artwork > VMOD_MENU_ART_PLAYERS && art == mod.artworks.end())
                || (control.artwork == VMOD_MENU_ART_PLAYERS && control.kind != VMOD_MENU_LABEL)
                || (control.flags & ~(VMOD_MENU_DISABLED | VMOD_MENU_ALIGN_LEFT | VMOD_MENU_ALIGN_RIGHT | VMOD_MENU_PRIMARY
                    | VMOD_MENU_ACCEPTS_DRAFT))
                || ((control.flags & VMOD_MENU_ACCEPTS_DRAFT)
                    && (control.kind != VMOD_MENU_BUTTON || !(input->flags & VMOD_MENU_COMMIT_EDIT_ON_CLICK)))
                || ((control.kind == VMOD_MENU_LABEL) != (control.action == 0))) return VMOD_INVALID_ARGUMENT;
            if (control.action) *actions_end++ = control.action;
            page.controls.push_back({control.kind, control.action, std::string(checked(control.text, 512)),
                control.x, control.y, control.width, control.height, control.font_size, control.artwork,
                control.flags, control.rgba});
            if (art != mod.artworks.end()) {
                auto& stored = page.controls.back();
                stored.image = art->second.path;
                stored.image_width = art->second.width;
                stored.image_height = art->second.height;
            }
        }
        std::sort(actions.begin(), actions_end);
        if (std::adjacent_find(actions.begin(), actions_end) != actions_end) return VMOD_INVALID_ARGUMENT;
        runtime.menu_owner_ = &mod;
        runtime.menu_page_ = std::move(page);
        ++runtime.menu_revision_;
        return VMOD_OK;
    });
}

vmod_status VMOD_CALL Runtime::Mod::get_menu_surface(void* context, vmod_menu_surface* output) {
    return call(context, [&](Mod& mod) -> vmod_status {
        const auto& read = mod.runtime.presentation_.get_menu_surface;
        if (!(mod.runtime.capabilities_ & VMOD_CAP_STYLED_MENU) || !read) return VMOD_NOT_SUPPORTED;
        if (!output) return VMOD_INVALID_ARGUMENT;
        *output = {};
        return read(*output);
    });
}

vmod_status VMOD_CALL Runtime::Mod::invoke_store_action(void* context, uint32_t command) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        const auto& invoke = runtime.presentation_.invoke_store_action;
        if (!(runtime.capabilities_ & VMOD_CAP_STYLED_MENU) || !invoke) return VMOD_NOT_SUPPORTED;
        if (command < VMOD_STORE_BACK || command > VMOD_STORE_TRICKS) return VMOD_INVALID_ARGUMENT;
        if (runtime.menu_owner_ && runtime.menu_owner_ != &mod) return VMOD_DUPLICATE;
        const auto status = invoke(command);
        if (status == VMOD_OK && runtime.menu_owner_ == &mod) runtime.close_menu_page();
        return status;
    });
}

vmod_status VMOD_CALL Runtime::Mod::get_menu_language(void* context, char* output) {
    return call(context, [&](Mod& mod) -> vmod_status {
        const auto& language = mod.runtime.presentation_.menu_language;
        if (!(mod.runtime.capabilities_ & VMOD_CAP_MENU_PAGE) || !language) return VMOD_NOT_SUPPORTED;
        if (!output) return VMOD_INVALID_ARGUMENT;
        const auto code = language();
        std::ranges::copy(code, output);
        return VMOD_OK;
    });
}

vmod_status VMOD_CALL Runtime::Mod::get_game_window(void* context, uintptr_t* output) {
    return call(context, [&](Mod& mod) -> vmod_status {
        if (!(mod.runtime.capabilities_ & VMOD_CAP_GAME_WINDOW)) return VMOD_NOT_SUPPORTED;
        if (!output) return VMOD_INVALID_ARGUMENT;
        *output = mod.runtime.presentation_.game_window;
        return *output ? VMOD_OK : VMOD_NOT_FOUND;
    });
}

}