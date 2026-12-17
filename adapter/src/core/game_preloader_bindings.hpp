#ifndef VECTOR_ADAPTER_GAME_PRELOADER_BINDINGS_HPP
#define VECTOR_ADAPTER_GAME_PRELOADER_BINDINGS_HPP

#include "game.hpp"

namespace vector_platform::game::preloader_binding {

inline constexpr Address root_table = 0x24A124;
inline constexpr Address preloader_table = 0x257674;
inline constexpr Address director_instance = 0x2E1668;
inline constexpr Address running_scene = 0x70;
inline constexpr Address pending_scene = 0x74;
inline constexpr Address node_children = 0xA8;
inline constexpr Address child_array = 0x14;
inline constexpr Address parent = 0xAC;
inline constexpr Address visible = 0xD3;
inline constexpr Address logo = 0x120;
inline constexpr Address backdrop = 0x124;
inline constexpr Address resource_count = 0x130;
inline constexpr Address loaded_resources = 0x134;
inline constexpr Address progress_total = 0x138;
inline constexpr Address progress_loaded = 0x13C;
inline constexpr Address resources = 0x144;
inline constexpr Address overlay = 0x150;
inline constexpr Address finished = 0x154;

}

#endif