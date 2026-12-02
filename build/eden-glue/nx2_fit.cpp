// What tools/shaders.py's fit() and strict(), and tools/compute.py's fit(), do to the recompiler's GLSL, in C++, so that it is
// done on the console: the text made GLSL ES 3.2 and given the port's names. Written with plain scanning, no regular
// expressions: the C++ library's are slow and use a thread's stack by the length of what they match, and a shader's lines are
// long. Each step says which line of the Python it is.
#include <cstdlib>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using std::string;
bool word(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }
bool digit(char c) { return c >= '0' && c <= '9'; }
bool hexd(char c) { return digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
bool space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }
bool starts(const string &s, size_t at, const char *what) { return s.compare(at, std::char_traits<char>::length(what), what) == 0; }
size_t digits(const string &s, size_t at) {  // (how many digits begin there)
    size_t n = 0;
    while (at + n < s.size() && digit(s[at + n])) n++;
    return n;
}
size_t spaces(const string &s, size_t at) {
    size_t n = 0;
    while (at + n < s.size() && space(s[at + n])) n++;
    return n;
}
size_t words(const string &s, size_t at) {
    size_t n = 0;
    while (at + n < s.size() && word(s[at + n])) n++;
    return n;
}
void replace_all(string &s, const string &from, const string &to) {
    for (size_t at = 0; (at = s.find(from, at)) != string::npos; at += to.size()) s.replace(at, from.size(), to);
}
std::vector<string> lines_of(const string &s) {
    std::vector<string> out;
    for (size_t at = 0; at < s.size();) {
        const size_t end = s.find('\n', at);
        out.push_back(s.substr(at, end == string::npos ? string::npos : end - at));
        if (end == string::npos) break;
        at = end + 1;
    }
    return out;
}
std::vector<long> numbers_after(const string &line, const char *head) {  // (the whole numbers of a line that begins so, in order)
    std::vector<long> out;
    if (line.compare(0, std::char_traits<char>::length(head), head)) return out;
    for (size_t at = 0; at < line.size();) {
        if (digit(line[at]) && (!at || !word(line[at - 1]))) {
            const size_t n = digits(line, at);
            out.push_back(std::strtol(line.substr(at, n).c_str(), nullptr, 10));
            at += n;
        } else at++;
    }
    return out;
}
// every NAME<digits> standing as a word of its own, given another text: what(the number) says which
template <class F>
void rename_numbered(string &s, const char *name, F what) {
    const size_t len = std::char_traits<char>::length(name);
    string out;
    out.reserve(s.size() + 256);
    size_t at = 0;
    while (at < s.size()) {
        if (starts(s, at, name) && (!at || !word(s[at - 1]))) {
            const size_t n = digits(s, at + len);
            if (n && (at + len + n >= s.size() || !word(s[at + len + n]))) {
                out += what(s.substr(at + len, n));
                at += len + n;
                continue;
            }
        }
        out += s[at++];
    }
    s.swap(out);
}

// "layout(binding=N) uniform TYPE texM" -> "uniform highp TYPE texM"   (re.sub, fit)
void samplers_plain(string &s) {
    static const char head[] = "layout(binding=";
    string out;
    out.reserve(s.size());
    size_t at = 0;
    while (at < s.size()) {
        if (starts(s, at, head)) {
            size_t p = at + sizeof head - 1;
            const size_t n = digits(s, p);
            if (n && p + n < s.size() && s[p + n] == ')') {
                p += n + 1;
                p += spaces(s, p);
                if (starts(s, p, "uniform")) {
                    const size_t gap = spaces(s, p + 7);
                    const size_t type = p + 7 + gap, tn = words(s, type);
                    const size_t gap2 = spaces(s, type + tn);
                    const size_t name = type + tn + gap2;
                    if (gap && tn && gap2 && starts(s, name, "tex")) {
                        const size_t dn = digits(s, name + 3);
                        if (dn && (name + 3 + dn >= s.size() || !word(s[name + 3 + dn]))) {
                            out += "uniform highp " + s.substr(type, tn) + " tex" + s.substr(name + 3, dn);
                            at = name + 3 + dn;
                            continue;
                        }
                    }
                }
            }
        }
        out += s[at++];
    }
    s.swap(out);
}
// "layout(std140,binding=N) uniform X_cbuf_M" -> "layout(std140, binding=K) uniform X_cbuf_M", K from M
void blocks_bound(string &s, int add) {
    static const char head[] = "layout(std140,binding=";
    string out;
    out.reserve(s.size() + 64);
    size_t at = 0;
    while (at < s.size()) {
        if (starts(s, at, head)) {
            size_t p = at + sizeof head - 1;
            const size_t n = digits(s, p);
            if (n && p + n < s.size() && s[p + n] == ')') {
                p += n + 1;
                p += spaces(s, p);
                if (starts(s, p, "uniform")) {
                    const size_t gap = spaces(s, p + 7);
                    const size_t name = p + 7 + gap, nn = words(s, name);
                    const string full = s.substr(name, nn);
                    const size_t mark = full.rfind("_cbuf_");
                    if (gap && mark != string::npos && mark > 0 && mark + 6 < full.size() && digits(full, mark + 6) == full.size() - mark - 6) {
                        const long bank = std::strtol(full.c_str() + mark + 6, nullptr, 10);
                        out += "layout(std140, binding=" + std::to_string(bank + add) + ") uniform " + full;
                        at = name + nn;
                        continue;
                    }
                }
            }
        }
        out += s[at++];
    }
    s.swap(out);
}
// "layout(location=N)<what>vec4 <in>N;" with <what> one of the given, -> made(N, which what)
template <class F>
void attributes(string &s, const std::vector<string> &whats, bool gap_before, const char *name, F made) {
    static const char head[] = "layout(location=";
    string out;
    out.reserve(s.size() + 256);
    size_t at = 0;
    while (at < s.size()) {
        if (starts(s, at, head)) {
            size_t p = at + sizeof head - 1;
            const size_t n = digits(s, p);
            if (n && p + n < s.size() && s[p + n] == ')') {
                const string number = s.substr(p, n);
                p += n + 1;
                if (gap_before) p += spaces(s, p);
                bool done = false;
                for (size_t w = 0; w < whats.size() && !done; w++) {
                    const string rest = whats[w] + name + number + ";";
                    if (s.compare(p, rest.size(), rest) == 0) {
                        out += made(number, w);
                        at = p + rest.size();
                        done = true;
                    }
                }
                if (done) continue;
            }
        }
        out += s[at++];
    }
    s.swap(out);
}
// (?m)^(u_N=)((?:int|abs)\([^;\n]+\));  ->  \1uint(\2);
void unsigned_given(string &s, bool every) {
    string out;
    out.reserve(s.size() + 1024);
    size_t at = 0;
    while (at < s.size()) {
        size_t end = s.find('\n', at);
        if (end == string::npos) end = s.size();
        bool done = false;
        if (starts(s, at, "u_")) {
            const size_t n = digits(s, at + 2);
            const size_t eq = at + 2 + n;
            if (n && eq < end && s[eq] == '=') {
                const size_t expr = eq + 1;
                if (!every) {  // (what begins int( or abs( and ends ) before the first ;)
                    const size_t semi = s.find(';', expr);
                    if ((starts(s, expr, "int(") || starts(s, expr, "abs(")) && semi != string::npos && semi < end && semi > expr + 4) {
                        // ([^;\n]+\) : as much as there is before the ;, back to its last ')'
                        size_t close = semi;
                        while (close > expr + 4 && s[close - 1] != ')') close--;
                        if (close > expr + 4 && close == semi) {
                            out += s.substr(at, expr - at) + "uint(" + s.substr(expr, semi - expr) + ");" + s.substr(semi + 1, end - semi - 1);
                            done = true;
                        }
                    }
                } else {  // (^(u_N=)(?!uint\()([^;\n]+);$ : the whole line is one statement)
                    if (!starts(s, expr, "uint(") && end > expr + 1 && s[end - 1] == ';' && s.find(';', expr) == end - 1) {
                        out += s.substr(at, expr - at) + "uint(" + s.substr(expr, end - 1 - expr) + ");";
                        done = true;
                    }
                }
            }
        }
        if (!done) out += s.substr(at, end - at);
        if (end < s.size()) out += '\n';
        at = end + 1;
    }
    s.swap(out);
}
// \b(\w+_cbuf\d+)\[([^\]\n]+)\]\[([^\]\n]+)\] : in an index with an unsigned variable, each whole number is unsigned
string unsigned_index(const string &index) {
    bool has = false;
    for (size_t at = 0; at + 2 < index.size() && !has; at++)
        if (index[at] == 'u' && index[at + 1] == '_' && (!at || !word(index[at - 1]))) {
            const size_t n = digits(index, at + 2);
            if (n && (at + 2 + n >= index.size() || !word(index[at + 2 + n]))) has = true;
        }
    if (!has) return index;
    string out;
    for (size_t at = 0; at < index.size();) {
        if (digit(index[at]) && (!at || !word(index[at - 1]))) {
            const size_t n = digits(index, at);
            out += index.substr(at, n);
            if (at + n >= index.size() || !word(index[at + n])) out += 'u';
            at += n;
        } else out += index[at++];
    }
    return out;
}
void block_indexes(string &s) {
    string out;
    out.reserve(s.size() + 1024);
    size_t at = 0;
    while (at < s.size()) {
        if (word(s[at]) && (!at || !word(s[at - 1]))) {
            const size_t n = words(s, at);
            const string name = s.substr(at, n);
            const size_t mark = name.rfind("_cbuf");
            const bool is = mark != string::npos && mark > 0 && mark + 5 < name.size() && digits(name, mark + 5) == name.size() - mark - 5;
            if (is && at + n < s.size() && s[at + n] == '[') {
                const size_t a0 = at + n + 1, a1 = s.find_first_of("]\n", a0);
                if (a1 != string::npos && s[a1] == ']' && a1 > a0 && a1 + 1 < s.size() && s[a1 + 1] == '[') {
                    const size_t b0 = a1 + 2, b1 = s.find_first_of("]\n", b0);
                    if (b1 != string::npos && s[b1] == ']' && b1 > b0) {
                        out += name + "[" + unsigned_index(s.substr(a0, a1 - a0)) + "][" + unsigned_index(s.substr(b0, b1 - b0)) + "]";
                        at = b1 + 1;
                        continue;
                    }
                }
            }
            out += name;
            at += n;
            continue;
        }
        out += s[at++];
    }
    s.swap(out);
}
// \butof\((0x[0-9A-Fa-f]+)\) -> utof(\1u)
void hex_unsigned(string &s) {
    string out;
    out.reserve(s.size() + 64);
    size_t at = 0;
    while (at < s.size()) {
        if (starts(s, at, "utof(0x") && (!at || !word(s[at - 1]))) {
            size_t p = at + 7, n = 0;
            while (p + n < s.size() && hexd(s[p + n])) n++;
            if (n && p + n < s.size() && s[p + n] == ')') {
                out += s.substr(at, 7 + n) + "u)";
                at = p + n + 1;
                continue;
            }
        }
        out += s[at++];
    }
    s.swap(out);
}
size_t literal(const string &s, size_t at) {  // (0x[0-9A-Fa-f]+|\d+)
    if (at + 2 < s.size() && s[at] == '0' && s[at + 1] == 'x' && hexd(s[at + 2])) {
        size_t n = 2;
        while (at + n < s.size() && hexd(s[at + n])) n++;
        return n;
    }
    return digits(s, at);
}
size_t operator_at(const string &s, size_t at) {  // \s*(?:==|!=|<=|>=|[+\-*/%&|^<>])\s*  (0: none)
    size_t p = at + spaces(s, at);
    if (p >= s.size()) return 0;
    if (p + 1 < s.size() && s[p + 1] == '=' && (s[p] == '=' || s[p] == '!' || s[p] == '<' || s[p] == '>')) p += 2;
    else if (string("+-*/%&|^<>").find(s[p]) != string::npos) p += 1;
    else return 0;
    p += spaces(s, p);
    return p - at;
}
// the two steps of strict()'s loop; whether anything was changed
bool literals_unsigned(string &s) {
    bool changed = false;
    string out;
    out.reserve(s.size() + 1024);
    size_t at = 0;
    while (at < s.size()) {  // ({UNSIGNED})({OPERATOR})({LITERAL})\b(?![.\w]) -> \1\2\3u
        size_t un = 0;
        if (!at || !word(s[at - 1])) {
            if (starts(s, at, "u_") && digits(s, at + 2)) un = 2 + digits(s, at + 2);
            else if (starts(s, at, "carry")) un = 5;
            else if (starts(s, at, "borrow")) un = 6;
            else {
                const size_t n = literal(s, at);
                if (n && at + n < s.size() && s[at + n] == 'u') un = n + 1;
            }
        }
        if (un) {
            const size_t op = operator_at(s, at + un);
            const size_t lit = op ? literal(s, at + un + op) : 0;
            const size_t after = at + un + op + lit;
            if (lit && (after >= s.size() || (!word(s[after]) && s[after] != '.'))) {
                out += s.substr(at, un + op + lit) + "u";
                at = after;
                changed = true;
                continue;
            }
        }
        out += s[at++];
    }
    s.swap(out);
    out.clear();
    at = 0;
    while (at < s.size()) {  // (?<![\w.])({LITERAL})({OPERATOR})(\bu_\d+\b) -> \1u\2\3
        if (digit(s[at]) && (!at || (!word(s[at - 1]) && s[at - 1] != '.'))) {
            const size_t lit = literal(s, at);
            const size_t op = lit ? operator_at(s, at + lit) : 0;
            const size_t var = at + lit + op;
            if (op && starts(s, var, "u_") && !word(s[var - 1])) {
                const size_t n = digits(s, var + 2);
                if (n && (var + 2 + n >= s.size() || !word(s[var + 2 + n]))) {
                    out += s.substr(at, lit) + "u" + s.substr(at + lit, op + 2 + n);
                    at = var + 2 + n;
                    changed = true;
                    continue;
                }
            }
        }
        out += s[at++];
    }
    s.swap(out);
    return changed;
}
void strict(string &s) {
    replace_all(s, "gl_FrontMaterial.ambient.a", "1.0");
    for (int k = 0; k < 4; k++)
        if (!literals_unsigned(s)) break;
    unsigned_given(s, true);
}
void first_line(string &s, const string &to) {  // ^#version [^\n]*  (the first there is)
    const size_t at = s.find("#version ");
    if (at == string::npos || (at && s[at - 1] != '\n')) return;
    size_t end = s.find('\n', at);
    if (end == string::npos) end = s.size();
    s.replace(at, end - at, to);
}
void extension_lines(string &s, bool every) {  // the whole lines "#extension ..." that OpenGL ES hasn't: emptied
    string out;
    out.reserve(s.size());
    for (size_t at = 0; at < s.size();) {
        size_t end = s.find('\n', at);
        if (end == string::npos) end = s.size();
        const string line = s.substr(at, end - at);
        bool drop = false;
        if (line.compare(0, 11, "#extension ") == 0) {
            if (every) drop = true;
            else
                for (const char *name : {"GL_ARB_separate_shader_objects", "GL_ARB_shading_language_420pack", "GL_ARB_shader_bit_encoding"}) {
                    const string head = string("#extension ") + name;
                    if (line.compare(0, head.size(), head) == 0) {
                        size_t p = head.size() + spaces(line, head.size());
                        if (p < line.size() && line[p] == ':') {
                            p++, p += spaces(line, p);
                            if (line.compare(p, 6, "enable") == 0 && p + 6 + spaces(line, p + 6) == line.size()) drop = true;
                        }
                    }
                }
        }
        if (!drop) out += line;
        if (end < s.size()) out += '\n';
        at = end + 1;
    }
    s.swap(out);
}
int count_uses(const string &s, const string &name) {  // uses of a texture that aren't asking its size
    int n = 0;
    for (size_t at = 0; (at = s.find(name, at)) != string::npos; at += name.size()) {
        if ((at && word(s[at - 1])) || (at + name.size() < s.size() && word(s[at + name.size()]))) continue;
        // (\w*\()? just before it
        bool measured = false;
        if (at && s[at - 1] == '(') {
            size_t b = at - 1;
            while (b && word(s[b - 1])) b--;
            const string fn = s.substr(b, at - b);
            measured = fn == "textureSize(" || fn == "textureQueryLevels(";
        }
        if (!measured) n++;
    }
    return n;
}
void rename_word(string &s, const string &from, const string &to) {
    string out;
    out.reserve(s.size());
    size_t at = 0;
    while (at < s.size()) {
        if (s.compare(at, from.size(), from) == 0 && (!at || !word(s[at - 1])) && (at + from.size() >= s.size() || !word(s[at + from.size()]))) {
            out += to;
            at += from.size();
        } else out += s[at++];
    }
    s.swap(out);
}
void declaration_gone(string &s, const string &name) {  // layout\(binding=\d+\)\s*uniform\s+\w+\s+NAME;
    static const char head[] = "layout(binding=";
    for (size_t at = 0; (at = s.find(head, at)) != string::npos; at++) {
        size_t p = at + sizeof head - 1;
        const size_t n = digits(s, p);
        if (!n || p + n >= s.size() || s[p + n] != ')') continue;
        p += n + 1, p += spaces(s, p);
        if (!starts(s, p, "uniform")) continue;
        const size_t gap = spaces(s, p + 7), type = p + 7 + gap, tn = words(s, type), gap2 = spaces(s, type + tn), nm = type + tn + gap2;
        if (!gap || !tn || !gap2 || s.compare(nm, name.size(), name) || nm + name.size() >= s.size() || s[nm + name.size()] != ';') continue;
        s.erase(at, nm + name.size() + 1 - at);
        at--;
    }
}
}  // namespace

std::string nx2_fit(const std::string &text, char stage, const std::string &info) {
    string shader = text;
    const bool compute = stage == 'c';
    std::map<long, string> lut;
    string marker;
    std::vector<string> head;  // (a compute shader's lines for the port)
    for (const string &line : lines_of(info)) {
        const auto tex = numbers_after(line, "tex ");
        // (0x168, word 90, on: a texture bound apart from its sampler, whose own handles begin at 0x568; the two are put
        // together in the shader. One texture read with two samplers is two names. 2026-11-29)
        // (The last number: the bank the handle is read from. 0 is the driver's own, with the textures a game binds; from 3 on they are the
        // game's uniform buffers, a game's handles among its numbers: named with the bank and the word. They were taken for those bound at
        // the same offset, and a third of Super Mario Bros. Wonder's textures were another's or none: its people and trees had no light.
        // 2026-11-30.)
        if (tex.size() == 5 && tex[4] != 0) {
            const long index = tex[0], offset = tex[1], count = tex[2], bank = tex[4];
            if (count != 1 || offset % 4 || offset < 0 || offset >= 65536 || tex[3] || bank < 3 || bank >= 3 + 14) throw std::runtime_error("a texture's handle is in a bank the port doesn't know");
            const string place = "b" + std::to_string(bank) + "w" + std::to_string(offset / 4);
            lut[index] = (compute ? string("ctex") : string(1, stage) + "tex") + place;
            if (compute) head.push_back("//nx2 texb " + std::to_string(bank) + " " + std::to_string(offset / 4));
        } else if (tex.size() == 5) {
            const long index = tex[0], offset = tex[1], count = tex[2], w = offset / 4;
            if (compute) {
                if (count != 1 || offset % 4) throw std::runtime_error("a texture read in a way the port doesn't know");
                lut[index] = "ctex" + std::to_string(w);
                head.push_back("//nx2 tex " + std::to_string(w));
            } else {
                if (count != 1 || offset % 4 || w < 8 || w >= 90 + 256 || w % 2 || (tex[3] && (w < 90 || tex[3] < 0x568 || tex[3] >= 0x568 + 8 * 128 || tex[3] % 8))) throw std::runtime_error("a texture read in a way the port doesn't know");
                lut[index] = string(1, stage) + "tex" + std::to_string(w);
                if (tex[3]) lut[index] += "s" + std::to_string((tex[3] - 0x568) / 8);
            }
        }
        const auto cbuf = numbers_after(line, "cbuf ");
        if (compute && cbuf.size() == 2) head.push_back("//nx2 cbuf " + std::to_string(cbuf[0]));
        const auto ssbo = numbers_after(line, "ssbo ");
        if (ssbo.size() == 5) {
            if (compute) {
                if (ssbo[1] != 0 || ssbo[3] != 1) throw std::runtime_error("a storage buffer found in a way the port doesn't know");
                head.push_back("//nx2 ssbo " + std::to_string(ssbo[0]) + " " + std::to_string(ssbo[2]) + " " + std::to_string(ssbo[4]));
            } else if (ssbo[1] == 0 && ssbo[3] == 1)
                marker += "\n//nx2 ssbo " + std::to_string(ssbo[0] + (stage == 'f' ? 8 : 0)) + " " + std::to_string(ssbo[2]) + " " + std::to_string(ssbo[4]);
        }
        if (compute && line.compare(0, 6, "image ") == 0) throw std::runtime_error("it writes into an image, which the port doesn't do for a compute shader yet");
    }
    if (compute) {
        // (tools/compute.py, fit: the group's size is in the text itself, read back for the head)
        long g[3] = {1, 1, 1};
        const char *names[3] = {"local_size_x=", "local_size_y=", "local_size_z="};
        for (int k = 0; k < 3; k++) {
            const size_t at = shader.find(names[k]);
            if (at != string::npos) g[k] = std::strtol(shader.c_str() + at + 13, nullptr, 10);
        }
        head.insert(head.begin(), "//nx2 group " + std::to_string(g[0]) + " " + std::to_string(g[1]) + " " + std::to_string(g[2]));
        string lines;
        for (const string &h : head) lines += h + "\n";
        first_line(shader, "#version 320 es\n" + lines + "precision highp float;\nprecision highp int;");
        extension_lines(shader, false);
        extension_lines(shader, true);
        if (shader.find("ballotARB") != string::npos || shader.find("readInvocationARB") != string::npos || shader.find("gl_SubGroup") != string::npos) {
            replace_all(shader, "ballotARB(", "subgroupBallot(");
            replace_all(shader, "readInvocationARB(", "subgroupShuffle(");
            replace_all(shader, "gl_SubGroupInvocationARB", "gl_SubgroupInvocationID");
            for (const char *m : {"Eq", "Ge", "Gt", "Le", "Lt"}) rename_word(shader, string("gl_SubGroup") + m + "MaskARB", string("gl_Subgroup") + m + "Mask");
            const size_t at = shader.find("precision highp float;");
            if (at != string::npos)
                shader.insert(at, "#extension GL_KHR_shader_subgroup_basic : require\n#extension GL_KHR_shader_subgroup_ballot : require\n"
                                  "#extension GL_KHR_shader_subgroup_shuffle : require\n");
        }
        replace_all(shader, "shared uint smem[0];", "");
        samplers_plain(shader);
        rename_numbered(shader, "tex", [&](const string &n) { return lut.at(std::strtol(n.c_str(), nullptr, 10)); });
        blocks_bound(shader, 48);
        replace_all(shader, "void main()", "\nvoid main()");
        unsigned_given(shader, false);
        hex_unsigned(shader);
        // (\b\w+_cbuf\d+\[[^\]\n]*\]\[[^\]\n]*)%4\] -> \1%4u]
        for (size_t at = 0; (at = shader.find("%4]", at)) != string::npos; at += 3) {
            const size_t open = shader.rfind('[', at);
            if (open != string::npos && open && shader[open - 1] == ']' && shader.find('\n', open) > at) shader.insert(at + 2, "u"), at++;
        }
        strict(shader);
        return shader;
    }
    // two textures at one place: the one only asked its size is the other
    std::map<string, std::vector<long>> places;
    for (const auto &[index, name] : lut) places[name].push_back(index);
    for (const auto &[name, indexes] : places) {
        if (indexes.size() < 2) continue;
        std::vector<long> measured, real;
        for (long i : indexes) (count_uses(shader, "tex" + std::to_string(i)) == 1 ? measured : real).push_back(i);
        // Several really read at one place: a shader of many ways reads what is bound there as a plain texture in one and as a 3D one in
        // another, and goes one of them. Those of one kind are one; each further kind is a texture of its own, named with "k" and a
        // number, which the port gives what is bound there if it is of that kind and an empty one if not (243 of Super Mario Bros. Wonder's
        // shaders, and a third of all it draws; 2026-11-30).
        std::vector<std::pair<string, long>> kinds;
        for (long i : real) {
            const string end = " tex" + std::to_string(i) + ";";
            const size_t at = shader.find(end);
            const size_t from = at == string::npos || !at ? string::npos : shader.rfind(' ', at - 1);
            if (from == string::npos) throw std::runtime_error("two textures of one shader at the same place");
            const string kind = shader.substr(from + 1, at - from - 1);
            long same = -1;
            for (const auto &k : kinds)
                if (k.first == kind) same = k.second;
            if (same < 0) {
                if (!kinds.empty()) lut[i] = name + "k" + std::to_string(kinds.size());
                kinds.emplace_back(kind, i);
            } else {
                declaration_gone(shader, "tex" + std::to_string(i));
                rename_word(shader, "tex" + std::to_string(i), "tex" + std::to_string(same));
            }
        }
        const long keep = real.empty() ? measured[0] : real[0];
        for (long i : measured)
            if (i != keep) {
                declaration_gone(shader, "tex" + std::to_string(i));
                rename_word(shader, "tex" + std::to_string(i), "tex" + std::to_string(keep));
            }
    }
    string layer;
    for (const string &line : lines_of(info)) {
        const auto l = numbers_after(line, "layer ");
        if (l.size() == 2 && l[1] >= 0 && l[1] <= 3 && stage == 'v' && layer.empty()) layer = "\n//nx2 layer v_" + std::to_string(l[0]) + "." + string(1, "xyzw"[l[1]]);
    }
    marker = layer + marker;
    if (stage == 'f') {  // layout\(std430,binding=(\d+)\)\s*buffer\s+fs_ssbo_  : bound from 8 up
        static const char at_[] = "layout(std430,binding=";
        for (size_t at = 0; (at = shader.find(at_, at)) != string::npos; at++) {
            const size_t p = at + sizeof at_ - 1, n = digits(shader, p);
            if (!n || p + n >= shader.size() || shader[p + n] != ')') continue;
            size_t q = p + n + 1;
            q += spaces(shader, q);
            if (!starts(shader, q, "buffer")) continue;
            const size_t gap = spaces(shader, q + 6);
            if (!gap || !starts(shader, q + 6 + gap, "fs_ssbo_")) continue;
            shader.replace(p, n, std::to_string(std::strtol(shader.substr(p, n).c_str(), nullptr, 10) + 8));
        }
    }
    first_line(shader, "#version 320 es" + marker + "\nprecision highp float;\nprecision highp int;");
    extension_lines(shader, false);
    samplers_plain(shader);
    rename_numbered(shader, "tex", [&](const string &n) { return lut.at(std::strtol(n.c_str(), nullptr, 10)); });
    blocks_bound(shader, stage == 'f' ? 16 : 0);
    if (stage == 'v') {
        attributes(shader, {"in vec4 "}, true, "in_attr", [](const string &n, size_t) { return "layout(location=" + n + ") in vec4 a_" + n + ";\n"; });
        rename_numbered(shader, "in_attr", [](const string &n) { return "a_" + n; });
        {  // \bftou\((a_\d+\.[xyzw])\) -> U(\1)
            string out;
            size_t at = 0;
            while (at < shader.size()) {
                if (starts(shader, at, "ftou(a_") && (!at || !word(shader[at - 1]))) {
                    const size_t n = digits(shader, at + 7), dot = at + 7 + n;
                    if (n && dot + 2 < shader.size() && shader[dot] == '.' && string("xyzw").find(shader[dot + 1]) != string::npos && shader[dot + 2] == ')') {
                        out += "U(" + shader.substr(at + 5, dot + 3 - (at + 5));
                        at = dot + 3;
                        continue;
                    }
                }
                out += shader[at++];
            }
            shader.swap(out);
        }
        attributes(shader, {"out vec4 "}, true, "out_attr", [](const string &n, size_t) { return "\nout vec4 v_" + n + ";\n"; });
        rename_numbered(shader, "out_attr", [](const string &n) { return "v_" + n; });
        replace_all(shader, "void main()", "\nuint U(float x) { return floatBitsToUint(x); }\nvoid main()");
    } else {
        const std::vector<string> kinds = {"flat in vec4 ", "smooth in vec4 ", "noperspective in vec4 ", "in vec4 "};
        attributes(shader, kinds, false, "in_attr", [&](const string &n, size_t w) { return "\n" + kinds[w].substr(0, kinds[w].size() - 8) + "in vec4 v_" + n + ";\n"; });
        rename_numbered(shader, "in_attr", [](const string &n) { return "v_" + n; });
        replace_all(shader, "void main()", "\nvoid main()");
    }
    unsigned_given(shader, false);
    block_indexes(shader);
    hex_unsigned(shader);
    {  // a texture of one dimension, which OpenGL ES hasn't: read as one of two, at its middle
        static const char decl[] = "uniform highp sampler1D ";
        std::vector<string> names;
        for (size_t at = 0; (at = shader.find(decl, at)) != string::npos; at++) {
            const size_t p = at + sizeof decl - 1, n = words(shader, p);
            if (n && p + n < shader.size() && shader[p + n] == ';') names.push_back(shader.substr(p, n));
        }
        for (const string &name : names) {
            replace_all(shader, "sampler1D " + name + ";", "sampler2D " + name + ";");
            const string call = "texture(" + name + ",";
            string out;
            size_t at = 0;
            while (at < shader.size()) {
                if (shader.compare(at, call.size(), call) == 0 && (!at || !word(shader[at - 1]))) {
                    const size_t p = at + call.size(), n = words(shader, p);
                    if (n && p + n < shader.size() && shader[p + n] == ')') {
                        out += call + "vec2(" + shader.substr(p, n) + ",0.5))";
                        at = p + n + 1;
                        continue;
                    }
                }
                out += shader[at++];
            }
            shader.swap(out);
        }
    }
    strict(shader);
    return shader;
}
