#pragma once

#include <string>

namespace spbridge {

// Encodes `text` as a double-quoted Lua string literal (non-ASCII bytes become \ddd escapes).
std::string LuaQuote(const std::string& text);

// Builds the Lua wrapper chunk that boots the Lua runtime scripts on the game's lua_State:
// defines xp/gp (writing to log_path via io), runs bridge_init.lua(xp, gp, ctx, mark, nil),
// loads main_runtime.lua, then applies the M.cfg overrides table literal.
// plugin_dir is the plugin package root (expects <plugin_dir>\lua\bridge_init.lua and
// <plugin_dir>\lua\main_runtime.lua). Returns an empty string when plugin_dir is empty.
std::string BuildWrapperSource(const std::wstring& plugin_dir, const std::wstring& log_path,
                               const std::string& overrides_literal);

}  // namespace spbridge
