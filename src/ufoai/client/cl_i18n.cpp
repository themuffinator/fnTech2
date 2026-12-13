/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

/*
 * Self-contained GNU gettext (.mo) binary translation catalog loader for
 * UFO: Alien Invasion 2.5 (zero libintl dependency).
 * Reads base/i18n/<lang>/LC_MESSAGES/ufoai.mo from UFO:AI's basedir or VFS
 * and falls back cleanly to the English source string when unavailable.
 */

#include "../ufoai_platform.h"
#include "cl_shared.h"
#include "../common/filesys.h"

namespace ufoai {

namespace {

struct MoCatalog {
    std::vector<uint8_t> data;
    bool swapped = false;
    uint32_t count = 0;
    uint32_t orig_off = 0;
    uint32_t trans_off = 0;

    void clear() {
        data.clear();
        swapped = false;
        count = 0;
        orig_off = 0;
        trans_off = 0;
    }

    uint32_t read32(size_t off) const {
        if (off + 4 > data.size()) return 0;
        uint32_t v = (uint32_t)data[off] |
                     ((uint32_t)data[off + 1] << 8) |
                     ((uint32_t)data[off + 2] << 16) |
                     ((uint32_t)data[off + 3] << 24);
        return swapped ? SDL_Swap32(v) : v;
    }

    bool load_bytes(const uint8_t* bytes, size_t len) {
        clear();
        if (!bytes || len < 28) return false;
        data.assign(bytes, bytes + len);
        uint32_t magic = read32(0);
        if (magic == 0x950412deu) {
            swapped = false;
        } else if (magic == 0xde120495u) {
            swapped = true;
        } else {
            clear();
            return false;
        }
        uint32_t rev = read32(4);
        if ((rev >> 16) > 1) {
            clear();
            return false;
        }
        count = read32(8);
        orig_off = read32(12);
        trans_off = read32(16);
        if (count > 200000u ||
            (size_t)orig_off + (size_t)count * 8u > data.size() ||
            (size_t)trans_off + (size_t)count * 8u > data.size()) {
            clear();
            return false;
        }
        return true;
    }

    const char* lookup(const char* msgid) const {
        if (!msgid || !*msgid || count == 0) return msgid;
        uint32_t lo = 0;
        uint32_t hi = count;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2u;
            uint32_t olen = read32((size_t)orig_off + (size_t)mid * 8u);
            uint32_t oofs = read32((size_t)orig_off + (size_t)mid * 8u + 4u);
            if ((size_t)oofs + (size_t)olen >= data.size()) return msgid;
            const char* key = (const char*)&data[oofs];
            int cmp = strcmp(msgid, key);
            if (cmp == 0) {
                uint32_t tlen = read32((size_t)trans_off + (size_t)mid * 8u);
                uint32_t tofs = read32((size_t)trans_off + (size_t)mid * 8u + 4u);
                if (tlen == 0 || (size_t)tofs + (size_t)tlen >= data.size())
                    return msgid;
                return (const char*)&data[tofs];
            }
            if (cmp < 0) hi = mid;
            else lo = mid + 1u;
        }
        return msgid;
    }
};

static MoCatalog g_mo;
static std::string g_textdomain_dir;
static std::string g_textdomain_name = "ufoai";

static bool try_load_mo_file(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 28 || sz > 16 * 1024 * 1024) {
        fclose(f);
        return false;
    }
    std::vector<uint8_t> buf((size_t)sz);
    size_t got = fread(buf.data(), 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) return false;
    return g_mo.load_bytes(buf.data(), buf.size());
}

} // namespace

void I18N_ReloadCatalog(const char* locale) {
    g_mo.clear();
    if (!locale || !*locale || strcmp(locale, "C") == 0 ||
        strcmp(locale, "POSIX") == 0 || strcmp(locale, "none") == 0) {
        return;
    }

    std::string loc = locale;
    /* Strip encoding suffix (.UTF-8) */
    size_t dot = loc.find('.');
    if (dot != std::string::npos) loc.resize(dot);

    std::vector<std::string> candidates;
    candidates.push_back(loc);
    size_t under = loc.find('_');
    if (under != std::string::npos) {
        candidates.push_back(loc.substr(0, under));
    }

    const char* base = UFOAI_GetBaseDir();
    std::string root = !g_textdomain_dir.empty()
        ? g_textdomain_dir
        : (std::string(base && *base ? base : ".") + "/base/i18n");

    for (const auto& c : candidates) {
        std::string full = root + "/" + c + "/LC_MESSAGES/" + g_textdomain_name + ".mo";
        if (try_load_mo_file(full)) {
            Com_Printf("Loaded translation catalog: %s (%u entries)\n", full.c_str(), g_mo.count);
            return;
        }
        /* Also try VFS path i18n/<lang>/LC_MESSAGES/ufoai.mo */
        std::string vfs = "i18n/" + c + "/LC_MESSAGES/" + g_textdomain_name + ".mo";
        byte* buf = nullptr;
        int len = FS_LoadFile(vfs.c_str(), &buf);
        if (len > 0 && buf) {
            bool ok = g_mo.load_bytes(buf, (size_t)len);
            FS_FreeFile(buf);
            if (ok) {
                Com_Printf("Loaded VFS translation catalog: %s (%u entries)\n", vfs.c_str(), g_mo.count);
                return;
            }
        }
    }
}

char* gettext(const char* msgid) {
    if (!msgid || !*msgid) return const_cast<char*>(msgid ? msgid : "");
    return const_cast<char*>(g_mo.lookup(msgid));
}

char* ngettext(const char* singular, const char* plural, unsigned long n) {
    const char* raw = g_mo.lookup(singular);
    if (raw != singular) {
        if (n == 1) return const_cast<char*>(raw);
        const char* second = raw + strlen(raw) + 1;
        if (*second) return const_cast<char*>(second);
        return const_cast<char*>(raw);
    }
    return const_cast<char*>((n == 1) ? singular : plural);
}

const char* bindtextdomain(const char* domainname, const char* dirname) {
    if (domainname && *domainname) g_textdomain_name = domainname;
    if (dirname && *dirname) g_textdomain_dir = dirname;
    return g_textdomain_dir.c_str();
}

const char* bind_textdomain_codeset(const char* /*domainname*/, const char* codeset) {
    return codeset ? codeset : "UTF-8";
}

const char* textdomain(const char* domainname) {
    if (domainname && *domainname) g_textdomain_name = domainname;
    const char* lang = Cvar_GetString("s_language");
    if (lang && *lang) I18N_ReloadCatalog(lang);
    return g_textdomain_name.c_str();
}

bool I18N_LoadFromMemoryForTest(const uint8_t* data, size_t len) {
    return g_mo.load_bytes(data, len);
}

void I18N_ClearForTest(void) {
    g_mo.clear();
}

} // namespace ufoai
