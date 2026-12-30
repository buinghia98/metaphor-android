// SPDX-License-Identifier: GPL-3.0-or-later
// bb-guide OUT.json --game DIR [--update DIR] [--lang en] [--force]
// The combat guide's enemies, made on the device from the player's own files (docs/mt/guide-live.md): level, HP, MP, what each
// element does to them and the names of their skills, from the battle tables and texts in the game's CRI archives.
//   {"version":1,"source":"..","lang":"en","enemies":{"<id>":{"name":..,"level":..,"hp":..,"mp":..,"aff":{"slash":"weak",..},"skills":[..]}}}
// and "weekdays":[5 words], "times":[7 words] when the texts have them.
// OUT.json is written aside and renamed. "source" names the archives (size and time) it was made from: the same again, and nothing is
// done. Reads only; the archives' tables of contents are undone with CRI's one fixed pattern, anything else that is not plain is refused.
//   bb-guide OUT.bin --buttons ...: instead, the game's own Xbox button sheet (docs/mt/legend.md).
//   bb-guide --check ...: the tables against each other as well (numbers only, no names are printed).
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

namespace {

using Bytes = std::vector<uint8_t>;
constexpr int VERSION = 1;   // the file's form, for its readers
constexpr int MAKER = 1;     // count up when what is written changes: files made before are made again
constexpr uint64_t TOC_LIMIT = 256u << 20, FILE_LIMIT = 64u << 20;

[[noreturn]] void fail(const std::string& what) { throw std::runtime_error(what); }

uint32_t le(const uint8_t* p, int n) {
    uint32_t v = 0;
    while (n--) v = v << 8 | p[n];
    return v;
}
uint32_t u16(const uint8_t* p) { return le(p, 2); }

// ---- MD5: the tables name their texts by the checksum of the text's name
std::string md5(const std::string& s) {
    static const int turn[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};
    uint32_t h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    Bytes d(s.begin(), s.end());
    d.push_back(0x80);
    while (d.size() % 64 != 56) d.push_back(0);
    for (int i = 0; i < 8; ++i) d.push_back((uint8_t)((uint64_t)s.size() * 8 >> 8 * i));
    for (size_t at = 0; at < d.size(); at += 64) {
        uint32_t a = h[0], b = h[1], c = h[2], e = h[3];
        for (int i = 0; i < 64; ++i) {
            uint32_t f;
            int g;
            if (i < 16) f = (b & c) | (~b & e), g = i;
            else if (i < 32) f = (e & b) | (~e & c), g = (5 * i + 1) % 16;
            else if (i < 48) f = b ^ c ^ e, g = (3 * i + 5) % 16;
            else f = c ^ (b | ~e), g = 7 * i % 16;
            const uint32_t k = (uint32_t)(std::fabs(std::sin(i + 1.0)) * 4294967296.0);
            const uint32_t n = a + f + k + le(&d[at + 4 * g], 4);
            const int r = turn[i / 16][i % 4];
            a = e, e = c, c = b, b += n << r | n >> (32 - r);
        }
        h[0] += a, h[1] += b, h[2] += c, h[3] += e;
    }
    std::string out;
    for (uint32_t v : h)
        for (int i = 0; i < 4; ++i) out += (char)(v >> 8 * i);
    return out;
}

// ---- The archive (written after mt-data's cpk.rs, by the same owner)
Bytes read_at(FILE* f, uint64_t at, uint64_t size) {
    Bytes b(size);
    if (fseeko(f, (off_t)at, SEEK_SET) || (size && fread(b.data(), 1, size, f) != size)) fail("an archive ends early");
    return b;
}

uint64_t be(const Bytes& d, uint64_t at, int n) {
    if (at + n > d.size()) fail("an archive's table ends early");
    uint64_t v = 0;
    for (int i = 0; i < n; ++i) v = v << 8 | d[at + i];
    return v;
}
int width(int kind) {
    static const int w[] = {1, 1, 2, 2, 4, 4, 8, 8, 4, 8, 4, 8};
    if (kind > 11) fail("an unknown kind of column");
    return w[kind];
}

// A CRI @UTF table: big-endian; a column is absent, shared by all rows, or each row's own.
struct Table {
    struct Column { int kind; uint64_t at; bool shared; };
    Bytes d;
    std::map<std::string, Column> columns;
    uint64_t rows = 0, row_size = 0, rows_at = 0, text_at = 0;

    Table(FILE* f, uint64_t at, const char* magic) {
        const Bytes head = read_at(f, at, 16);
        const uint64_t size = le(&head[8], 4) | (uint64_t)le(&head[12], 4) << 32;
        if (std::memcmp(head.data(), magic, 4) || size > TOC_LIMIT) fail("not a CRI archive");
        d = read_at(f, at + 16, size);
        if (d.size() < 32) fail("an archive's table ends early");
        if (std::memcmp(d.data(), "@UTF", 4)) {
            uint8_t with = 0x5f;
            for (uint8_t& b : d) b ^= with, with = (uint8_t)(with * 0x15);
        }
        if (std::memcmp(d.data(), "@UTF", 4)) fail("an archive's table is not readable");
        rows_at = be(d, 10, 2) + 8, text_at = be(d, 12, 4) + 8;
        const uint64_t count = be(d, 24, 2);
        row_size = be(d, 26, 2), rows = be(d, 28, 4);
        uint64_t q = 32, in_row = 0;
        for (uint64_t i = 0; i < count; ++i) {
            const int flags = (int)be(d, q, 1), kind = flags & 15, size = width(kind);
            const std::string name = string(be(d, q + 1, 4));
            q += 5;
            if (flags >> 4 == 3 || flags >> 4 == 7) columns[name] = {kind, q, true}, q += size;
            else if (flags >> 4 == 5) columns[name] = {kind, in_row, false}, in_row += size;
        }
    }
    std::string string(uint64_t at) const {
        const uint64_t from = text_at + at;
        const void* end = from < d.size() ? std::memchr(&d[from], 0, d.size() - from) : nullptr;
        if (!end) fail("a name outside an archive's table");
        return {(const char*)&d[from], (const char*)end};
    }
    uint64_t number(uint64_t row, const char* name) const {
        const auto c = columns.find(name);
        if (c == columns.end()) fail(std::string("an archive's table has no ") + name);
        return be(d, c->second.shared ? c->second.at : rows_at + row * row_size + c->second.at, width(c->second.kind));
    }
    std::string text(uint64_t row, const char* name) const { return string(number(row, name)); }
};

// CRILAYLA: read as bits from the end backwards, giving the file from its end backwards; the first 256 bytes lie open.
Bytes unpack(const Bytes& d, uint64_t size) {
    constexpr uint64_t OPEN = 256;
    if (d.size() < 16 + OPEN || std::memcmp(d.data(), "CRILAYLA", 8)) fail("a file is packed in an unknown way");
    const uint64_t rest = le(&d[8], 4), packed = le(&d[12], 4);
    if (rest + OPEN != size || 16 + packed + OPEN > d.size()) fail("a packed file has another size than the table says");
    Bytes out(size);
    std::copy_n(&d[16 + packed], OPEN, out.begin());
    uint64_t next = 16 + packed, to = size;
    uint32_t held = 0, have = 0;
    auto bits = [&](uint32_t n) {
        while (have < n) {
            if (next == 16) fail("a packed file ends early");
            held = held << 8 | d[--next], have += 8;
        }
        have -= n;
        return held >> have & ((1u << n) - 1);
    };
    while (to > OPEN) {
        if (!bits(1)) {
            out[--to] = (uint8_t)bits(8);
            continue;
        }
        const uint64_t far = bits(13) + 3;
        uint64_t run = 3;
        static const uint32_t steps[] = {2, 3, 5, 8};
        for (int i = 0;; i += i < 3) {
            const uint32_t more = bits(steps[i]);
            run += more;
            if (more != (1u << steps[i]) - 1) break;
        }
        if (run > to - OPEN || to - 1 + far >= size) fail("a packed file points outside itself");
        while (run--) --to, out[to] = out[to + far];
    }
    return out;
}

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c += 32;
    return s;
}

struct Files {
    struct Place { std::shared_ptr<FILE> file; uint64_t at, held, size; };
    std::map<std::string, Place> places;

    // Of the files wanted, those this archive has: they win over what was added before.
    void add(const std::string& path, const std::set<std::string>& wanted) {
        std::shared_ptr<FILE> f(fopen(path.c_str(), "rb"), [](FILE* p) { if (p) fclose(p); });
        if (!f) fail("cannot read an archive of the game");
        const Table head(f.get(), 0, "CPK ");
        const uint64_t toc_at = head.number(0, "TocOffset"), base = std::min(toc_at, head.number(0, "ContentOffset"));
        const Table toc(f.get(), toc_at, "TOC ");
        for (uint64_t r = 0; r < toc.rows; ++r) {
            const std::string name = lower(toc.text(r, "DirName") + "/" + toc.text(r, "FileName"));
            if (wanted.count(name))
                places[name] = {f, base + toc.number(r, "FileOffset"), toc.number(r, "FileSize"), toc.number(r, "ExtractSize")};
        }
    }
    bool has(const std::string& name) const { return places.count(name) != 0; }
    Bytes read(const std::string& name) const {
        const auto p = places.find(name);
        if (p == places.end()) fail("no file " + name + " in the game's archives");
        if (p->second.held > FILE_LIMIT || p->second.size > FILE_LIMIT) fail(name + " is too large");
        Bytes held = read_at(p->second.file.get(), p->second.at, p->second.held);
        return p->second.held == p->second.size ? held : unpack(held, p->second.size);
    }
};

// ---- Texts (.msg): "@NAME" then a block of lines in { }; marks in < >
std::string plain_words(const std::string& s) {
    std::string out;
    bool mark = false, space = false;
    for (char c : s) {
        if (c == '<') { mark = true; continue; }
        if (mark) { mark = c != '>'; continue; }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') { space = !out.empty(); continue; }
        if (space) out += ' ', space = false;
        out += c;
    }
    return out;
}
void add_texts(std::map<std::string, std::string>& texts, const Bytes& file) {
    std::string name, words;
    bool inside = false;
    for (size_t at = 0; at < file.size();) {
        size_t end = at;
        while (end < file.size() && file[end] != '\n') ++end;
        std::string line((const char*)&file[at], end - at);
        at = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        const size_t from = line.find_first_not_of(" \t");
        const std::string bare = from == std::string::npos ? "" : line.substr(from);
        if (inside) {
            if (bare == "}") texts[md5(name)] = plain_words(words), inside = false, name.clear(), words.clear();
            else words += line + "\n";
        } else if (!bare.empty() && bare[0] == '@') {
            const size_t a = bare.find_first_not_of(" \t", 1);
            name = a == std::string::npos ? "" : bare.substr(a, bare.find_first_of(" \t", a) - a);
        } else if (bare == "{" && !name.empty()) {
            inside = true;
        }
    }
}

// ---- The battle tables (mt-data's battle.rs): records without a head, the place is the number
struct Records {
    Bytes d;
    size_t size, count;
    Records(Bytes from, size_t record, size_t skip = 0) : d(std::move(from)), size(record) {
        if (d.size() < skip) fail("a battle table is too short");
        d.erase(d.begin(), d.begin() + (ptrdiff_t)skip);
        count = d.size() / size;
        for (size_t i = count * size; i < d.size(); ++i)
            if (d[i]) fail("a battle table's records have another size: another version of the game?");
    }
    const uint8_t* operator[](size_t i) const { return &d[i * size]; }
};

const char* const ELEMENTS[] = {"slash", "pierce", "strike", "fire", "ice", "electric", "wind", "light", "dark", "almighty"};
const char* takes(int kind) {
    switch (kind & 0x1f) {
        case 1: return "null";
        case 2: return "repel";
        case 4: return "drain";
        case 8: return "weak";
        case 16: return "resist";
        default: return "normal";
    }
}

std::string quoted(const std::string& s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') out += '\\', out += (char)c;
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); out += b; }
        else out += (char)c;
    }
    return out + "\"";
}

constexpr const char* GENERAL = "system/system_general.msg";
constexpr const char* SHEET = "common/ui/ss/button.apk";
constexpr const char *PROMPT = "common/effect/icon/xbox_icon_0061.epl", *OWN_PROMPT = "ps4/effect/icon/icon_0061.epl";
std::string head_of(const std::string& source, const std::string& lang) {
    return "{\"version\":" + std::to_string(VERSION) + ",\"source\":" + quoted(source) + ",\"lang\":" + quoted(lang) + ",";
}

struct Made { std::string json; size_t named = 0; };

Made make(const Files& files, const std::string& lang, const std::string& source, bool check) {
    const std::string tables = "common/battle/table/", words = lang + "/message/";
    const Records enemy(files.read(tables + "enemy.tbl"), 100), aff(files.read(tables + "enemyaffinity.tbl"), 38);
    const Records skill(files.read(tables + "skill.tbl"), 34);
    const Bytes ids = files.read("common/init/data/enemyid.bin");
    if (ids.size() < 16 || std::memcmp(ids.data(), "ENEM", 4)) fail("enemyid.bin is not a list of enemies");
    const Records id(ids, 18, 16);
    std::map<std::string, std::string> texts;
    add_texts(texts, files.read(words + "enemyname.msg"));
    for (const char* n : {"system/skill_message_1.msg", "system/skill_message_2.msg"})
        if (files.has(words + n)) add_texts(texts, files.read(words + n));
    const auto text = [&](const uint8_t* sum) {
        const auto t = texts.find(std::string((const char*)sum, 16));
        return t == texts.end() ? std::string() : t->second;
    };
    Made made;
    size_t skills_seen = 0, skills_nameless = 0, odd_kinds = 0, no_aff = 0;
    std::string& out = made.json;
    out = head_of(source, lang);
    // The game's own words for what guide.state counts: weekday 0 to 4 and time 0 to 6.
    if (files.has(words + GENERAL)) {
        std::map<std::string, std::string> general;
        add_texts(general, files.read(words + GENERAL));
        for (const auto& [key, name, count] : {std::tuple("weekdays", "Week", 5), std::tuple("times", "Time", 7)}) {
            std::string list;
            for (int i = 1; i <= count; ++i) {
                const auto t = general.find(md5(std::string("System_General_") + name + "_0" + std::to_string(i)));
                if (t == general.end() || t->second.empty()) { list.clear(); break; }
                list += (i > 1 ? "," : "") + quoted(t->second);
            }
            if (!list.empty()) out += std::string("\"") + key + "\":[" + list + "],";
        }
    }
    out += "\"enemies\":{";
    for (size_t i = 1; i < std::min(enemy.count, id.count); ++i) {
        const uint8_t* e = enemy[i];
        const std::string name = text(id[i]);
        const uint32_t level = u16(e + 4), hp = le(e + 8, 4), mp = u16(e + 12);
        if (name.empty() || !hp) continue;
        if (level > 200 || hp > 10000000) fail("enemy.tbl has impossible numbers: another version of the game?");
        out += made.named++ ? ",\n" : "\n";
        out += quoted(std::to_string(i)) + ":{\"name\":" + quoted(name) + ",\"level\":" + std::to_string(level) +
               ",\"hp\":" + std::to_string(hp) + ",\"mp\":" + std::to_string(mp) + ",\"aff\":{";
        if (i < aff.count) {
            for (int c = 0; c < 10; ++c) {
                const int kind = aff[i][2 * c + 1];
                if ((kind & 0x1f) & ((kind & 0x1f) - 1)) ++odd_kinds;   // more than one answer at once
                out += std::string(c ? "," : "") + "\"" + ELEMENTS[c] + "\":\"" + takes(kind) + "\"";
            }
        } else ++no_aff;
        out += "},\"skills\":[";
        std::vector<std::string> seen;
        for (int k = 22; k < 38; k += 2) {
            const uint32_t s = u16(e + k);
            if (!s) continue;
            ++skills_seen;
            const std::string n = s < skill.count ? text(skill[s] + 2) : "";
            if (n.empty()) { ++skills_nameless; continue; }
            if (std::find(seen.begin(), seen.end(), n) != seen.end()) continue;
            out += (seen.empty() ? "" : ",") + quoted(n);
            seen.push_back(n);
        }
        out += "]}";
    }
    out += "\n}}\n";
    if (!made.named) fail("no enemy has a name: another version of the game, or no texts in this language");
    if (check) {
        // Every fight's enemies must be real ones, and what an attack skill's element says must be one of the elements.
        const Records fight(files.read(tables + "encount.tbl"), 28);
        size_t fights = 0, empty = 0;
        for (size_t i = 0; i < fight.count; ++i) {
            bool any = false;
            for (int k = 8; k < 20; k += 2) {
                const uint32_t e = u16(fight[i] + k);
                if (!e) continue;
                any = true;
                if (e >= enemy.count || !le(enemy[e] + 8, 4)) ++empty;
            }
            fights += any;
        }
        printf("check: %zu enemy records, %zu named; %zu affinity rows, %zu missing, %zu with two answers at once; %zu skill records; "
               "%zu skills of enemies, %zu without a name; %zu fights, %zu enemies in them that are none\n",
               enemy.count, made.named, aff.count, no_aff, odd_kinds, skill.count, skills_seen, skills_nameless, fights, empty);
    }
    return made;
}

bool exists(const std::string& p) { return access(p.c_str(), R_OK) == 0; }

std::string first_line(const std::string& path) {
    std::string s;
    if (FILE* f = fopen(path.c_str(), "rb")) {
        for (int c; (c = getc(f)) != EOF && c != '\n' && s.size() < 4096;) s += (char)c;
        fclose(f);
    }
    return s;
}

void write_whole(const std::string& path, const std::string& text) {
    const std::string aside = path + ".tmp";
    FILE* f = fopen(aside.c_str(), "wb");
    if (!f) fail("cannot write " + aside);
    const bool ok = fwrite(text.data(), 1, text.size(), f) == text.size() && !fflush(f) && !fsync(fileno(f));
    if (fclose(f) || !ok || rename(aside.c_str(), path.c_str())) {
        unlink(aside.c_str());
        fail("cannot write " + path);
    }
}

// ---- BC7 (after mt-data's bc7.rs, by the same owner; the public format)
struct Bc7Mode { int subsets, partition, rotation, select, colour, alpha; bool own_low, shared_low; int index, index2; };
const Bc7Mode BC7_MODES[8] = {{3, 4, 0, 0, 4, 0, true, false, 3, 0}, {2, 6, 0, 0, 6, 0, false, true, 3, 0},
    {3, 6, 0, 0, 5, 0, false, false, 2, 0}, {2, 6, 0, 0, 7, 0, true, false, 2, 0}, {1, 0, 2, 1, 5, 6, false, false, 2, 3},
    {1, 0, 2, 0, 7, 8, false, false, 2, 2}, {1, 0, 0, 0, 7, 7, true, false, 4, 0}, {2, 6, 0, 0, 5, 5, true, false, 2, 0}};
const uint16_t BC7_TWO[64] = {

    0xcccc, 0x8888, 0xeeee, 0xecc8, 0xc880, 0xfeec, 0xfec8, 0xec80, 0xc800, 0xffec, 0xfe80, 0xe800, 0xffe8, 0xff00, 0xfff0, 0xf000,
    0xf710, 0x008e, 0x7100, 0x08ce, 0x008c, 0x7310, 0x3100, 0x8cce, 0x088c, 0x3110, 0x6666, 0x366c, 0x17e8, 0x0ff0, 0x718e, 0x399c,
    0xaaaa, 0xf0f0, 0x5a5a, 0x33cc, 0x3c3c, 0x55aa, 0x9696, 0xa55a, 0x73ce, 0x13c8, 0x324c, 0x3bdc, 0x6996, 0xc33c, 0x9966, 0x0660,
    0x0272, 0x04e4, 0x4e40, 0x2720, 0xc936, 0x936c, 0x39c6, 0x639c, 0x9336, 0x9cc6, 0x817e, 0xe718, 0xccf0, 0x0fcc, 0x7744, 0xee22,};
const uint32_t BC7_THREE[64] = {

    0xaa685050, 0x6a5a5040, 0x5a5a4200, 0x5450a0a8, 0xa5a50000, 0xa0a05050, 0x5555a0a0, 0x5a5a5050,
    0xaa550000, 0xaa555500, 0xaaaa5500, 0x90909090, 0x94949494, 0xa4a4a4a4, 0xa9a59450, 0x2a0a4250,
    0xa5945040, 0x0a425054, 0xa5a5a500, 0x55a0a0a0, 0xa8a85454, 0x6a6a4040, 0xa4a45000, 0x1a1a0500,
    0x0050a4a4, 0xaaa59090, 0x14696914, 0x69691400, 0xa08585a0, 0xaa821414, 0x50a4a450, 0x6a5a0200,
    0xa9a58000, 0x5090a0a8, 0xa8a09050, 0x24242424, 0x00aa5500, 0x24924924, 0x24499224, 0x50a50a50,
    0x500aa550, 0xaaaa4444, 0x66660000, 0xa5a0a5a0, 0x50a050a0, 0x69286928, 0x44aaaa44, 0x66666600,
    0xaa444444, 0x54a854a8, 0x95809580, 0x96969600, 0xa85454a8, 0x80959580, 0xaa141414, 0x96960000,
    0xaaaa1414, 0xa05050a0, 0xa0a5a5a0, 0x96000000, 0x40804080, 0xa9a8a9a8, 0xaaaaaa44, 0x2a4a5254,};
const uint8_t BC7_ANCHOR_TWO[64] = {

    15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 2, 8, 2, 2, 8, 8, 15, 2, 8, 2, 2, 8, 8, 2, 2,
    15, 15, 6, 8, 2, 8, 15, 15, 2, 8, 2, 2, 2, 15, 15, 6, 6, 2, 6, 8, 15, 15, 2, 2, 15, 15, 15, 15, 15, 2, 2, 15,};
const uint8_t BC7_ANCHOR_THREE[2][64] = {

    {3, 3, 15, 15, 8, 3, 15, 15, 8, 8, 6, 6, 6, 5, 3, 3, 3, 3, 8, 15, 3, 3, 6, 10, 5, 8, 8, 6, 8, 5, 15, 15,
     8, 15, 3, 5, 6, 10, 8, 15, 15, 3, 15, 5, 15, 15, 15, 15, 3, 15, 5, 5, 5, 8, 5, 10, 5, 10, 8, 13, 15, 12, 3, 3},
    {15, 8, 8, 3, 15, 15, 3, 8, 15, 15, 15, 15, 15, 15, 15, 8, 15, 8, 15, 3, 15, 8, 15, 8, 3, 15, 6, 10, 15, 15, 10, 8,
     15, 3, 15, 10, 10, 8, 9, 10, 6, 15, 8, 15, 3, 6, 6, 8, 15, 3, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 3, 15, 15, 8},};

void bc7_block(const uint8_t* block, uint8_t out[16][4]) {
    std::memset(out, 0, 64);
    int mode = 0;
    while (mode < 8 && !(block[0] >> mode & 1)) ++mode;
    if (mode == 8) return;   // reserved: transparent black
    const Bc7Mode& m = BC7_MODES[mode];
    int bit = mode + 1;
    const auto take = [&](int n) {
        uint32_t v = 0;
        for (int i = 0; i < n; ++i, ++bit) v |= (uint32_t)(block[bit / 8] >> (bit % 8) & 1) << i;
        return v;
    };
    const int partition = (int)take(m.partition), rotation = (int)take(m.rotation);
    const bool select = take(m.select) != 0;
    const int ends = m.subsets * 2;
    uint32_t e[6][4] = {}, low[6] = {};
    for (int c = 0; c < 4; ++c)
        for (int i = 0; i < ends; ++i) e[i][c] = take(c < 3 ? m.colour : m.alpha);
    if (m.own_low)
        for (int i = 0; i < ends; ++i) low[i] = take(1);
    else if (m.shared_low)
        for (int i = 0; i < m.subsets; ++i) low[2 * i] = low[2 * i + 1] = take(1);
    for (int i = 0; i < ends; ++i)
        for (int c = 0; c < 4; ++c) {
            const int bits = c < 3 ? m.colour : m.alpha;
            if (!bits) { e[i][c] = 255; continue; }
            uint32_t x = e[i][c];
            int n = bits;
            if (m.own_low || m.shared_low) x = x << 1 | low[i], ++n;
            x <<= 8 - n;
            e[i][c] = x | x >> n;
        }
    const auto group = [&](int p) {
        return m.subsets == 1 ? 0 : m.subsets == 2 ? BC7_TWO[partition] >> p & 1 : (int)(BC7_THREE[partition] >> (2 * p) & 3);
    };
    int first[16], second[16] = {};
    for (int p = 0; p < 16; ++p) {
        const int g = group(p);
        const bool anchor = g == 0 ? p == 0 : p == (m.subsets == 2 ? BC7_ANCHOR_TWO[partition] : BC7_ANCHOR_THREE[g - 1][partition]);
        first[p] = (int)take(m.index - anchor);
    }
    if (m.index2)
        for (int p = 0; p < 16; ++p) second[p] = (int)take(m.index2 - (p == 0));
    const auto weight = [](int bits, int i) -> uint32_t {
        static const uint32_t two[] = {0, 21, 43, 64}, three[] = {0, 9, 18, 27, 37, 46, 55, 64},
                              four[] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
        return bits == 2 ? two[i] : bits == 3 ? three[i] : four[i];
    };
    for (int p = 0; p < 16; ++p) {
        const uint32_t one = weight(m.index, first[p]), other = m.index2 ? weight(m.index2, second[p]) : one;
        const uint32_t colour = m.index2 && select ? other : one, alpha = m.index2 && !select ? other : one;
        const int g = group(p);
        for (int c = 0; c < 4; ++c) {
            const uint32_t w = c < 3 ? colour : alpha;
            out[p][c] = (uint8_t)((e[2 * g][c] * (64 - w) + e[2 * g + 1][c] * w + 32) >> 6);
        }
        if (rotation) std::swap(out[p][3], out[p][rotation - 1]);
    }
}

// ---- The game's own Xbox set of button pictures, for the button legend (docs/mt/legend.md)
// LZ4 as the picture packs hold it.
Bytes lz4(const uint8_t* d, size_t n, size_t size) {
    Bytes out;
    size_t at = 0;
    const auto byte = [&]() -> uint32_t { if (at >= n) fail("packed data ends early"); return d[at++]; };
    const auto longer = [&](uint32_t have) {
        size_t all = have;
        if (have == 15)
            for (uint32_t more = 255; more == 255;) more = byte(), all += more;
        return all;
    };
    while (at < n) {
        const uint32_t token = byte();
        const size_t plain = longer(token >> 4);
        if (plain > n - at || out.size() + plain > size) fail("packed data is wrong");
        out.insert(out.end(), d + at, d + at + plain);
        at += plain;
        if (at >= n) break;
        size_t back = byte();
        back |= (size_t)byte() << 8;
        size_t run = longer(token & 15) + 4;
        if (!back || back > out.size() || out.size() + run > size) fail("packed data is wrong");
        while (run--) out.push_back(out[out.size() - back]);
    }
    if (out.size() != size) fail("packed data has another size than said");
    return out;
}
// The one file of a PACK (.apk): a 16-byte head, 288 bytes of entry; its body may be ZZZ0 (LZ4).
Bytes pack_first(const Bytes& d) {
    if (d.size() < 304 || std::memcmp(d.data(), "PACK", 4) || le(&d[8], 4) < 1) fail("not a picture pack");
    const uint64_t size = le(&d[16 + 256], 4), from = le(&d[16 + 280], 4);
    if (from > d.size() || size > d.size() - from) fail("a picture pack ends early");
    const uint8_t* body = d.data() + from;
    if (size < 40 || std::memcmp(body, "ZZZ0", 4)) return {body, body + size};
    const uint64_t whole = le(body + 12, 4), packed = le(body + 32, 4), at = le(body + 36, 4);
    if (whole > FILE_LIMIT || at > size || packed > size - at) fail("a picture pack ends early");
    return lz4(body + at, packed, whole);
}
// The button at the speech bubble over a character's head is no picture but two flat meshes of one colour each, the last
// two of an effect file: the sign and the disk with a hole for it (docs/mt/legend.md).
struct Flat { uint32_t points, indices; Bytes corners, list; float colour[3]; };
std::vector<Flat> flat_meshes(const Bytes& d) {
    // Head: flags 0x1e (triangles, material, two bounds), fields 2 (a position alone: 12 bytes), triangles, u16 1 (16-bit
    // indices), corners, 5 bytes; then the corners, the indices and the material's name (u16 length).
    std::vector<Flat> found;
    for (size_t at = 0; at + 23 < d.size(); ++at) {
        if (d[at] != 0x1e || le(&d[at], 4) != 0x1e || le(&d[at + 4], 4) != 2 || le(&d[at + 12], 2) != 1) continue;
        const uint64_t indices = le(&d[at + 8], 4) * 3, points = le(&d[at + 14], 4), corners = at + 23;
        if (!indices || !points || points > 65535 || indices > FILE_LIMIT) continue;
        const uint64_t list = corners + points * 12, name = list + indices * 2;
        if (name + 2 > d.size()) continue;
        const uint64_t length = le(&d[name], 2);
        if (!length || length > 64 || name + 2 + length > d.size()) continue;
        Flat m{(uint32_t)points, (uint32_t)indices, {d.begin() + corners, d.begin() + list}, {d.begin() + list, d.begin() + name}, {}};
        bool good = true;
        for (size_t i = 0; good && i < indices; ++i) good = le(&m.list[2 * i], 2) < points;
        if (!good) continue;
        // The material: the same name, a checksum, u32, then its base colour.
        const auto from = d.begin() + name, to = from + 2 + length, first = std::search(d.begin(), from, from, to);
        const size_t colour = first - d.begin() + 2 + length + 8;
        if (first == from || colour + 12 > at) continue;
        std::memcpy(m.colour, &d[colour], 12);
        found.push_back(std::move(m));
        at = name;
    }
    return found;
}
std::vector<Flat> prompt_meshes(const Bytes& file) {
    std::vector<Flat> all = flat_meshes(file);
    // The bubble's two first, the same in every set.
    if (all.size() != 4) fail("the prompt's meshes are not as expected: another version of the game?");
    return {all.end() - 2, all.end()};
}
// As video_core/texture_cache/bb_legend_prompt.cpp counts them.
uint64_t prompt_print(const Bytes& d, size_t width) {
    uint64_t print = 0xCBF29CE484222325ull;
    for (size_t at = 0, end = width == 2 ? d.size() / 4 * 4 : d.size(); at < end; at += width) print = (print ^ le(&d[at], (int)width)) * 0x100000001B3ull;
    return print;
}
std::string prompt_part(const Files& files) {
    std::string made("BBPRM1\0\0", 8);
    const auto word = [&](uint32_t v) { for (int i = 0; i < 4; ++i) made += (char)(v >> 8 * i); };
    for (const Flat& m : prompt_meshes(files.read(PROMPT))) {
        word(m.points), word(m.indices);
        made.append((const char*)m.colour, 12);
        made.append(m.corners.begin(), m.corners.end());
        made.append(m.list.begin(), m.list.end());
    }
    return made;
}
// OUT: "BBBTN1\0\0", the 512x512 sheet's BC7 blocks (262144 bytes), then the same as RGBA (1048576 bytes); then, if they are
// there, the prompt's meshes (ReadPrompt in bb_legend_prompt.h).
void write_buttons(const std::string& out, const Files& files, bool check) {
    const Bytes dds = pack_first(files.read(SHEET));
    constexpr size_t HEAD = 148, BLOCKS = 128 * 128 * 16;
    if (dds.size() != HEAD + BLOCKS || std::memcmp(dds.data(), "DDS ", 4) || le(&dds[12], 4) != 512 || le(&dds[16], 4) != 512 ||
        std::memcmp(&dds[84], "DX10", 4) || (le(&dds[128], 4) != 98 && le(&dds[128], 4) != 99))
        fail("the button sheet is not as expected: another version of the game?");
    std::string made("BBBTN1\0\0", 8);
    made.append((const char*)&dds[HEAD], BLOCKS);
    std::string rgba(512 * 512 * 4, '\0');
    for (size_t i = 0; i < 128 * 128; ++i) {
        uint8_t px[16][4];
        bc7_block(&dds[HEAD + 16 * i], px);
        for (int p = 0; p < 16; ++p)
            std::memcpy(&rgba[((i / 128 * 4 + p / 4) * 512 + i % 128 * 4 + p % 4) * 4], px[p], 4);
    }
    made += rgba;
    try {
        made += prompt_part(files);
        printf("bb-guide: prompt meshes\n");
    } catch (const std::exception& e) {
        printf("bb-guide: without the prompt's meshes: %s\n", e.what());
    }
    if (check && files.has(OWN_PROMPT))   // what the GPU library has to know of the one the game loads: numbers only
        for (const Flat& m : prompt_meshes(files.read(OWN_PROMPT)))
            printf("check: prompt %u %u %016llx %016llx\n", m.indices, m.points, (unsigned long long)prompt_print(m.list, 2),
                   (unsigned long long)prompt_print(m.corners, 4));
    write_whole(out, made);
}

int run(int argc, char** argv) {
    std::string out, game, update, lang = "en";
    bool check = false, force = false, buttons = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto value = [&]() -> std::string { if (++i >= argc) fail(a + " needs a value"); return argv[i]; };
        if (a == "--game") game = value();
        else if (a == "--update") update = value();
        else if (a == "--lang") lang = value();
        else if (a == "--check") check = true;
        else if (a == "--force") force = true;
        else if (a == "--buttons") buttons = true;
        else if (out.empty() && a[0] != '-') out = a;
        else fail("usage: bb-guide OUT.json --game DIR [--update DIR] [--lang en] [--check] [--force]");
    }
    if (out.empty() || game.empty()) fail("usage: bb-guide OUT.json --game DIR [--update DIR] [--lang en] [--check] [--force]");
    if (lang.empty() || lang.find_first_not_of("abcdefghijklmnopqrstuvwxyz_-") != std::string::npos) fail("no such language");
    // Later ones win: the update's patch over the game's.
    std::vector<std::string> archives;
    for (const char* n : {"initial.cpk", "base.cpk", "localize.cpk"})
        if (exists(game + "/" + n)) archives.push_back(game + "/" + n);
    for (const std::string& d : {game, update})
        if (!d.empty() && exists(d + "/patch.cpk")) archives.push_back(d + "/patch.cpk");
    if (archives.empty()) fail("no archives of the game there");
    if (buttons) {
        unlink(out.c_str());   // never an older version's sheet
        Files files;
        for (const std::string& p : archives) files.add(p, {SHEET, PROMPT, OWN_PROMPT});
        write_buttons(out, files, check);
        printf("bb-guide: button sheet\n");
        return 0;
    }
    std::string source = "maker:" + std::to_string(MAKER);
    for (const std::string& p : archives) {
        struct stat st {};
        if (stat(p.c_str(), &st)) fail("cannot read an archive of the game");
        source += " " + p.substr(p.rfind('/') + 1) + ":" + std::to_string((long long)st.st_size) + ":" +
                  std::to_string((long long)st.st_mtime);
    }
    const std::string head = head_of(source, lang);
    if (!force && !check && first_line(out).compare(0, head.size(), head) == 0) {
        printf("bb-guide: kept\n");
        return 0;
    }
    std::set<std::string> wanted;
    for (const char* n : {"enemy", "enemyaffinity", "skill", "encount"}) wanted.insert(std::string("common/battle/table/") + n + ".tbl");
    wanted.insert("common/init/data/enemyid.bin");
    for (const std::string& l : {lang, std::string("en")})
        for (const char* n : {"enemyname", "system/skill_message_1", "system/skill_message_2", "system/system_general"}) wanted.insert(l + "/message/" + n + ".msg");
    Files files;
    for (const std::string& p : archives) files.add(p, wanted);
    if (lang != "en" && !files.has(lang + "/message/enemyname.msg")) {
        printf("bb-guide: no texts in \"%s\", English instead\n", lang.c_str());
        lang = "en";
    }
    if (check)
        for (const auto& p : files.places) printf("  %s: %llu bytes\n", p.first.c_str(), (unsigned long long)p.second.size);
    const Made made = make(files, lang, source, check);
    write_whole(out, made.json);
    printf("bb-guide: %zu enemies\n", made.named);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& e) {
        fprintf(stderr, "bb-guide: %s\n", e.what());
        return 1;
    }
}
