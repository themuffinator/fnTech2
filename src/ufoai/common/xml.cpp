/*
Copyright (C) 2002-2013 UFO: Alien Invasion.
Copyright (C) 2026 fnTech2 contributors.

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.
*/

#include "xml.h"
#include "../shared/cxx.h"

namespace ufoai {

struct xmlAttr_t {
    std::string name;
    std::string value;
};

struct mxml_node_s {
    bool is_xml_decl = false;
    std::string name;
    std::vector<xmlAttr_t> attrs;
    mxml_node_s* parent = nullptr;
    mxml_node_s* child = nullptr;
    mxml_node_s* last_child = nullptr;
    mxml_node_s* next = nullptr;
    mxml_node_s* prev = nullptr;
};

static void xml_append_child(mxml_node_t* parent, mxml_node_t* child) {
    if (!parent || !child) return;
    child->parent = parent;
    child->prev = parent->last_child;
    child->next = nullptr;
    if (parent->last_child) {
        parent->last_child->next = child;
    } else {
        parent->child = child;
    }
    parent->last_child = child;
}

static void xml_unlink(mxml_node_t* node) {
    if (!node || !node->parent) return;
    mxml_node_t* p = node->parent;
    if (node->prev) node->prev->next = node->next;
    else p->child = node->next;
    if (node->next) node->next->prev = node->prev;
    else p->last_child = node->prev;
    node->parent = nullptr;
    node->prev = nullptr;
    node->next = nullptr;
}

mxml_node_t* mxmlNewXML(const char* version) {
    mxml_node_t* n = new mxml_node_t();
    n->is_xml_decl = true;
    n->name = "?xml";
    mxmlElementSetAttr(n, "version", (version && *version) ? version : "1.0");
    mxmlElementSetAttr(n, "encoding", "utf-8");
    return n;
}

mxml_node_t* mxmlNewElement(mxml_node_t* parent, const char* name) {
    if (!name || !*name) return nullptr;
    mxml_node_t* n = new mxml_node_t();
    n->name = name;
    if (parent) xml_append_child(parent, n);
    return n;
}

void mxmlElementSetAttr(mxml_node_t* node, const char* name, const char* value) {
    if (!node || !name || !*name || !value) return;
    for (auto& a : node->attrs) {
        if (a.name == name) {
            a.value = value;
            return;
        }
    }
    node->attrs.push_back(xmlAttr_t{ name, value });
}

const char* mxmlElementGetAttr(const mxml_node_t* node, const char* name) {
    if (!node || !name || !*name) return nullptr;
    for (const auto& a : node->attrs) {
        if (a.name == name) return a.value.c_str();
    }
    return nullptr;
}

void mxmlDelete(mxml_node_t* node) {
    if (!node) return;
    xml_unlink(node);
    mxml_node_t* c = node->child;
    while (c) {
        mxml_node_t* next = c->next;
        c->parent = nullptr;
        c->prev = nullptr;
        c->next = nullptr;
        mxmlDelete(c);
        c = next;
    }
    delete node;
}

static void xml_append_escaped(std::string& out, const std::string& s) {
    for (unsigned char ch : s) {
        switch (ch) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        case '\'': out += "&apos;"; break;
        default: out.push_back((char)ch); break;
        }
    }
}

static void xml_serialize_node(const mxml_node_t* node, std::string& out) {
    if (!node) return;
    if (node->is_xml_decl) {
        out += "<?xml";
        for (const auto& a : node->attrs) {
            out += ' ';
            out += a.name;
            out += "=\"";
            xml_append_escaped(out, a.value);
            out += '"';
        }
        out += "?>\n";
        for (const mxml_node_t* c = node->child; c; c = c->next) {
            xml_serialize_node(c, out);
        }
        return;
    }

    out += '<';
    out += node->name;
    for (const auto& a : node->attrs) {
        out += ' ';
        out += a.name;
        out += "=\"";
        xml_append_escaped(out, a.value);
        out += '"';
    }
    if (!node->child) {
        out += " />\n";
        return;
    }
    out += ">\n";
    for (const mxml_node_t* c = node->child; c; c = c->next) {
        xml_serialize_node(c, out);
    }
    out += "</";
    out += node->name;
    out += ">\n";
}

int mxmlSaveString(mxml_node_t* node, char* buffer, int bufsize, void* /*cb*/) {
    if (!node) return -1;
    std::string out;
    out.reserve(4096);
    xml_serialize_node(node, out);
    const int needed = (int)out.size();
    if (buffer && bufsize > 0) {
        int copy_len = needed < (bufsize - 1) ? needed : (bufsize - 1);
        if (copy_len > 0) memcpy(buffer, out.data(), (size_t)copy_len);
        buffer[copy_len] = '\0';
    }
    return needed;
}

static bool xml_is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool xml_is_name_char(char c) {
    unsigned char uc = (unsigned char)c;
    return isalnum(uc) || c == '_' || c == '-' || c == ':' || c == '.';
}

static std::string xml_unescape(const char* start, const char* end) {
    std::string out;
    out.reserve((size_t)(end - start));
    for (const char* p = start; p < end; ) {
        if (*p == '&') {
            const char* semi = p + 1;
            while (semi < end && *semi != ';' && (semi - p) < 12) semi++;
            if (semi < end && *semi == ';') {
                std::string ent(p + 1, (size_t)(semi - (p + 1)));
                if (ent == "amp") { out.push_back('&'); p = semi + 1; continue; }
                if (ent == "lt") { out.push_back('<'); p = semi + 1; continue; }
                if (ent == "gt") { out.push_back('>'); p = semi + 1; continue; }
                if (ent == "quot") { out.push_back('"'); p = semi + 1; continue; }
                if (ent == "apos") { out.push_back('\''); p = semi + 1; continue; }
                if (!ent.empty() && ent[0] == '#') {
                    unsigned long cp = 0;
                    if (ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X'))
                        cp = strtoul(ent.c_str() + 2, nullptr, 16);
                    else
                        cp = strtoul(ent.c_str() + 1, nullptr, 10);
                    if (cp > 0 && cp < 0x80) {
                        out.push_back((char)cp);
                    } else if (cp >= 0x80 && cp < 0x800) {
                        out.push_back((char)(0xC0 | (cp >> 6)));
                        out.push_back((char)(0x80 | (cp & 0x3F)));
                    } else if (cp >= 0x800 && cp < 0x10000) {
                        out.push_back((char)(0xE0 | (cp >> 12)));
                        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                        out.push_back((char)(0x80 | (cp & 0x3F)));
                    }
                    p = semi + 1;
                    continue;
                }
            }
        }
        out.push_back(*p++);
    }
    return out;
}

static bool xml_parse_attrs(const char*& p, mxml_node_t* node, bool is_pi) {
    while (*p) {
        while (*p && xml_is_space(*p)) p++;
        if (!*p) return false;
        if (is_pi && p[0] == '?' && p[1] == '>') return true;
        if (!is_pi && (p[0] == '>' || (p[0] == '/' && p[1] == '>'))) return true;

        const char* name_start = p;
        while (*p && xml_is_name_char(*p)) p++;
        if (p == name_start) return false;
        std::string attr_name(name_start, (size_t)(p - name_start));

        while (*p && xml_is_space(*p)) p++;
        if (*p != '=') return false;
        p++;
        while (*p && xml_is_space(*p)) p++;
        char quote = *p;
        if (quote != '"' && quote != '\'') return false;
        p++;
        const char* val_start = p;
        while (*p && *p != quote) p++;
        if (*p != quote) return false;
        std::string attr_val = xml_unescape(val_start, p);
        p++;

        mxmlElementSetAttr(node, attr_name.c_str(), attr_val.c_str());
    }
    return false;
}

xmlNode_t* XML_Parse(const char* buffer) {
    if (!buffer || !*buffer) return nullptr;

    const char* p = buffer;
    /* Skip UTF-8 BOM if present */
    if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF)
        p += 3;

    mxml_node_t* root = nullptr;
    std::vector<mxml_node_t*> stack;

    while (*p) {
        const char* lt = strchr(p, '<');
        if (!lt) break;
        p = lt + 1;
        if (!*p) break;

        /* Comment: <!-- ... --> */
        if (p[0] == '!' && p[1] == '-' && p[2] == '-') {
            const char* end = strstr(p + 3, "-->");
            if (!end) { mxmlDelete(root); return nullptr; }
            p = end + 3;
            continue;
        }
        /* CDATA: <![CDATA[ ... ]]> */
        if (!strncmp(p, "![CDATA[", 8)) {
            const char* end = strstr(p + 8, "]]>");
            if (!end) { mxmlDelete(root); return nullptr; }
            p = end + 3;
            continue;
        }
        /* DOCTYPE or declaration */
        if (p[0] == '!') {
            const char* end = strchr(p, '>');
            if (!end) { mxmlDelete(root); return nullptr; }
            p = end + 1;
            continue;
        }
        /* Processing instruction: <?xml ... ?> */
        if (p[0] == '?') {
            p++;
            const char* name_start = p;
            while (*p && xml_is_name_char(*p)) p++;
            std::string pi_name(name_start, (size_t)(p - name_start));
            mxml_node_t* pi_node = nullptr;
            if (!root && (pi_name == "xml" || pi_name == "XML")) {
                pi_node = new mxml_node_t();
                pi_node->is_xml_decl = true;
                pi_node->name = "?xml";
                root = pi_node;
                stack.push_back(root);
            }
            mxml_node_t temp;
            if (!xml_parse_attrs(p, pi_node ? pi_node : &temp, true)) {
                const char* end = strstr(p, "?>");
                if (!end) { mxmlDelete(root); return nullptr; }
                p = end + 2;
            } else {
                p += 2; /* skip ?> */
            }
            continue;
        }
        /* Closing tag: </name> */
        if (p[0] == '/') {
            p++;
            while (*p && xml_is_space(*p)) p++;
            const char* name_start = p;
            while (*p && xml_is_name_char(*p)) p++;
            std::string close_name(name_start, (size_t)(p - name_start));
            while (*p && *p != '>') p++;
            if (*p != '>') { mxmlDelete(root); return nullptr; }
            p++;

            if (stack.empty()) {
                mxmlDelete(root);
                return nullptr;
            }
            /* Pop matching element (leave synthetic ?xml root on stack) */
            if (!stack.back()->is_xml_decl && stack.back()->name == close_name) {
                stack.pop_back();
            } else {
                mxmlDelete(root);
                return nullptr;
            }
            continue;
        }
        /* Opening tag: <name ...> or <name .../> */
        const char* name_start = p;
        while (*p && xml_is_name_char(*p)) p++;
        if (p == name_start) { mxmlDelete(root); return nullptr; }
        std::string tag_name(name_start, (size_t)(p - name_start));

        if (!root) {
            /* Match Mini-XML: XML_GetNode(topNode, "savegame") looks at children of topNode */
            root = mxmlNewXML("1.0");
            stack.push_back(root);
        }

        mxml_node_t* elem = mxmlNewElement(stack.back(), tag_name.c_str());
        if (!xml_parse_attrs(p, elem, false)) {
            mxmlDelete(root);
            return nullptr;
        }
        if (p[0] == '/' && p[1] == '>') {
            p += 2;
        } else if (p[0] == '>') {
            p++;
            stack.push_back(elem);
        } else {
            mxmlDelete(root);
            return nullptr;
        }
    }

    /* All non-decl tags must be cleanly closed */
    if (!root || stack.size() != 1 || !stack[0]->is_xml_decl || !root->child) {
        mxmlDelete(root);
        return nullptr;
    }
    return root;
}

void XML_AddString(xmlNode_t* parent, const char* name, const char* value) {
    if (value) mxmlElementSetAttr(parent, name, value);
}

void XML_AddStringValue(xmlNode_t* parent, const char* name, const char* value) {
    if (value && value[0] != '\0') mxmlElementSetAttr(parent, name, value);
}

void XML_AddBool(xmlNode_t* parent, const char* name, bool value) {
    mxmlElementSetAttr(parent, name, value ? "true" : "false");
}

void XML_AddBoolValue(xmlNode_t* parent, const char* name, bool value) {
    if (value) mxmlElementSetAttr(parent, name, "true");
}

void XML_AddFloat(xmlNode_t* parent, const char* name, float value) {
    XML_AddDouble(parent, name, value);
}

void XML_AddFloatValue(xmlNode_t* parent, const char* name, float value) {
    XML_AddDoubleValue(parent, name, value);
}

void XML_AddDouble(xmlNode_t* parent, const char* name, double value) {
    char txt[64];
    snprintf(txt, sizeof(txt), "%f", value);
    mxmlElementSetAttr(parent, name, txt);
}

void XML_AddDoubleValue(xmlNode_t* parent, const char* name, double value) {
    if (value) {
        char txt[64];
        snprintf(txt, sizeof(txt), "%f", value);
        mxmlElementSetAttr(parent, name, txt);
    }
}

void XML_AddByte(xmlNode_t* parent, const char* name, byte value) {
    XML_AddLong(parent, name, value);
}

void XML_AddByteValue(xmlNode_t* parent, const char* name, byte value) {
    XML_AddLongValue(parent, name, value);
}

void XML_AddShort(xmlNode_t* parent, const char* name, short value) {
    XML_AddLong(parent, name, value);
}

void XML_AddShortValue(xmlNode_t* parent, const char* name, short value) {
    XML_AddLongValue(parent, name, value);
}

void XML_AddInt(xmlNode_t* parent, const char* name, int value) {
    XML_AddLong(parent, name, value);
}

void XML_AddIntValue(xmlNode_t* parent, const char* name, int value) {
    XML_AddLongValue(parent, name, value);
}

void XML_AddLong(xmlNode_t* parent, const char* name, long value) {
    char txt[64];
    snprintf(txt, sizeof(txt), "%ld", value);
    mxmlElementSetAttr(parent, name, txt);
}

void XML_AddLongValue(xmlNode_t* parent, const char* name, long value) {
    if (value) {
        char txt[64];
        snprintf(txt, sizeof(txt), "%ld", value);
        mxmlElementSetAttr(parent, name, txt);
    }
}

void XML_AddPos3(xmlNode_t* parent, const char* name, const vec3_t pos) {
    xmlNode_t* t = mxmlNewElement(parent, name);
    XML_AddFloat(t, "x", pos[0]);
    XML_AddFloat(t, "y", pos[1]);
    XML_AddFloat(t, "z", pos[2]);
}

void XML_AddPos2(xmlNode_t* parent, const char* name, const vec2_t pos) {
    xmlNode_t* t = mxmlNewElement(parent, name);
    XML_AddFloat(t, "x", pos[0]);
    XML_AddFloat(t, "y", pos[1]);
}

void XML_AddDate(xmlNode_t* parent, const char* name, const int day, const int sec) {
    xmlNode_t* t = mxmlNewElement(parent, name);
    XML_AddInt(t, "day", day);
    XML_AddInt(t, "sec", sec);
}

xmlNode_t* XML_AddNode(xmlNode_t* parent, const char* name) {
    return mxmlNewElement(parent, name);
}

bool XML_GetBool(xmlNode_t* parent, const char* name, const bool defaultval) {
    const char* txt = mxmlElementGetAttr(parent, name);
    if (!txt) return defaultval;
    if (!strcmp(txt, "true") || !strcmp(txt, "1")) return true;
    if (!strcmp(txt, "false") || !strcmp(txt, "0")) return false;
    return defaultval;
}

int XML_GetInt(xmlNode_t* parent, const char* name, const int defaultval) {
    const char* txt = mxmlElementGetAttr(parent, name);
    if (!txt) return defaultval;
    return atoi(txt);
}

short XML_GetShort(xmlNode_t* parent, const char* name, const short defaultval) {
    const char* txt = mxmlElementGetAttr(parent, name);
    if (!txt) return defaultval;
    return (short)atoi(txt);
}

long XML_GetLong(xmlNode_t* parent, const char* name, const long defaultval) {
    const char* txt = mxmlElementGetAttr(parent, name);
    if (!txt) return defaultval;
    return atol(txt);
}

const char* XML_GetString(xmlNode_t* parent, const char* name) {
    const char* str = mxmlElementGetAttr(parent, name);
    return str ? str : "";
}

float XML_GetFloat(xmlNode_t* parent, const char* name, const float defaultval) {
    const char* txt = mxmlElementGetAttr(parent, name);
    if (!txt) return defaultval;
    return (float)atof(txt);
}

double XML_GetDouble(xmlNode_t* parent, const char* name, const double defaultval) {
    const char* txt = mxmlElementGetAttr(parent, name);
    if (!txt) return defaultval;
    return atof(txt);
}

xmlNode_t* XML_GetPos2(xmlNode_t* parent, const char* name, vec2_t pos) {
    xmlNode_t* p = XML_GetNode(parent, name);
    if (!p) return nullptr;
    pos[0] = XML_GetFloat(p, "x", 0);
    pos[1] = XML_GetFloat(p, "y", 0);
    return p;
}

xmlNode_t* XML_GetNextPos2(xmlNode_t* actual, xmlNode_t* parent, const char* name, vec2_t pos) {
    xmlNode_t* p = XML_GetNextNode(actual, parent, name);
    if (!p) return nullptr;
    pos[0] = XML_GetFloat(p, "x", 0);
    pos[1] = XML_GetFloat(p, "y", 0);
    return p;
}

xmlNode_t* XML_GetPos3(xmlNode_t* parent, const char* name, vec3_t pos) {
    xmlNode_t* p = XML_GetNode(parent, name);
    if (!p) return nullptr;
    pos[0] = XML_GetFloat(p, "x", 0);
    pos[1] = XML_GetFloat(p, "y", 0);
    pos[2] = XML_GetFloat(p, "z", 0);
    return p;
}

xmlNode_t* XML_GetNextPos3(xmlNode_t* actual, xmlNode_t* parent, const char* name, vec3_t pos) {
    xmlNode_t* p = XML_GetNextNode(actual, parent, name);
    if (!p) return nullptr;
    pos[0] = XML_GetFloat(p, "x", 0);
    pos[1] = XML_GetFloat(p, "y", 0);
    pos[2] = XML_GetFloat(p, "z", 0);
    return p;
}

xmlNode_t* XML_GetDate(xmlNode_t* parent, const char* name, int* day, int* sec) {
    xmlNode_t* p = XML_GetNode(parent, name);
    if (!p) return nullptr;
    *day = XML_GetInt(p, "day", 0);
    *sec = XML_GetInt(p, "sec", 0);
    return p;
}

xmlNode_t* XML_GetNode(xmlNode_t* parent, const char* name) {
    if (!parent) return nullptr;
    for (mxml_node_t* c = parent->child; c; c = c->next) {
        if (!name || c->name == name) return c;
    }
    return nullptr;
}

xmlNode_t* XML_GetNextNode(xmlNode_t* current, xmlNode_t* parent, const char* name) {
    if (!current) return XML_GetNode(parent, name);
    for (mxml_node_t* c = current->next; c; c = c->next) {
        if (parent && c->parent != parent) break;
        if (!name || c->name == name) return c;
    }
    return nullptr;
}

} // namespace ufoai
