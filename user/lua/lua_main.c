/* KnitOS Lua 5.4 launcher (CLI + CGI-friendly stdin/stdout). */
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern char** g_lua_envp;

static int report(lua_State* L, int st) {
    if (st != LUA_OK) {
        const char* msg = lua_tostring(L, -1);
        fprintf(stderr, "lua: %s\n", msg ? msg : "(error)");
        lua_pop(L, 1);
        return 1;
    }
    return 0;
}

static void openlibs(lua_State* L) {
    luaL_requiref(L, "_G", luaopen_base, 1); lua_pop(L, 1);
    luaL_requiref(L, LUA_COLIBNAME, luaopen_coroutine, 1); lua_pop(L, 1);
    luaL_requiref(L, LUA_TABLIBNAME, luaopen_table, 1); lua_pop(L, 1);
    luaL_requiref(L, LUA_IOLIBNAME, luaopen_io, 1); lua_pop(L, 1);
    luaL_requiref(L, LUA_OSLIBNAME, luaopen_os, 1); lua_pop(L, 1);
    luaL_requiref(L, LUA_STRLIBNAME, luaopen_string, 1); lua_pop(L, 1);
    luaL_requiref(L, LUA_MATHLIBNAME, luaopen_math, 1); lua_pop(L, 1);
    luaL_requiref(L, LUA_UTF8LIBNAME, luaopen_utf8, 1); lua_pop(L, 1);
    luaL_requiref(L, LUA_DBLIBNAME, luaopen_debug, 1); lua_pop(L, 1);
}

static void set_arg(lua_State* L, int argc, char** argv, int from) {
    lua_newtable(L);
    int n = 0;
    for (int i = from; i < argc; i++) {
        lua_pushstring(L, argv[i]);
        lua_rawseti(L, -2, n++);
    }
    lua_setglobal(L, "arg");
}

int main(int argc, char** argv, char** envp) {
    g_lua_envp = envp;
    lua_State* L = luaL_newstate();
    if (!L) { fprintf(stderr, "lua: cannot create state\n"); return 1; }
    openlibs(L);
    int st = LUA_OK;
    const char* script = 0;
    int i = 1;
    int ran = 0;
    while (i < argc) {
        if (!strcmp(argv[i], "-v")) {
            printf("%s  Copyright (C) 1994-2025 Lua.org, PUC-Rio\n", LUA_RELEASE);
            ran = 1;
            i++;
        } else if (!strcmp(argv[i], "-e") && i + 1 < argc) {
            set_arg(L, argc, argv, i + 2);
            st = luaL_loadbufferx(L, argv[i + 1], strlen(argv[i + 1]),
                                  "=(command line)", "t");
            if (st == LUA_OK) st = lua_pcall(L, 0, 0, 0);
            if (report(L, st)) return 1;
            ran = 1;
            i += 2;
        } else if (!strcmp(argv[i], "--")) {
            i++;
            if (i < argc) script = argv[i];
            break;
        } else if (argv[i][0] == '-') {
            i++;
        } else {
            script = argv[i];
            break;
        }
    }
    if (script) {
        set_arg(L, argc, argv, i + 1);
        st = luaL_loadfilex(L, script, "t");
        if (st == LUA_OK) st = lua_pcall(L, 0, 0, 0);
        if (report(L, st)) return 1;
    } else if (st == LUA_OK && !ran) {
        /* Read a program from stdin when no script is given. */
        static char buf[65536];
        size_t n = fread(buf, 1, sizeof(buf), stdin);
        if (n > 0) {
            st = luaL_loadbufferx(L, buf, n, "=stdin", "t");
            if (st == LUA_OK) st = lua_pcall(L, 0, 0, 0);
            if (report(L, st)) return 1;
        } else {
            printf("Lua %s\n", LUA_RELEASE);
        }
    }
    /* Process exit reclaims everything; skipping lua_close avoids the slow
       O(n^2) free walk of the small freestanding heap on one-shot scripts. */
    return 0;
}
