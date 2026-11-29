// epub 纯文字提取实现。只依赖 FILE* / 标准库 / 注入的 inflate 回调，
// 不直接依赖 ESP-IDF，便于主机 g++ 编译验证核心逻辑。
#include "book_epub.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctype.h>

namespace book_epub {
namespace {

void diag_set(char *diag, size_t cap, const char *s)
{
    if (!diag || cap == 0) return;
    size_t i = 0;
    while (s[i] && i + 1 < cap) { diag[i] = s[i]; ++i; }
    diag[i] = '\0';
}

uint16_t rd16(const uint8_t *p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t rd32(const uint8_t *p)
{
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

// ---------- 可增长缓冲 ----------
struct Buf {
    char *p = nullptr;
    size_t len = 0;
    size_t cap = 0;
    const Alloc *a = nullptr;

    bool reserve(size_t need)
    {
        if (need <= cap) return true;
        size_t nc = cap ? cap : 256;
        while (nc < need) {
            if (nc > (SIZE_MAX / 2)) { nc = need; break; }
            nc *= 2;
        }
        char *q = static_cast<char *>(a->malloc_fn(nc));
        if (!q) return false;
        if (p) { if (len) std::memcpy(q, p, len); a->free_fn(p); }
        p = q;
        cap = nc;
        return true;
    }
    bool append(const char *s, size_t n)
    {
        if (n == 0) return true;
        if (!reserve(len + n + 1)) return false;
        std::memcpy(p + len, s, n);
        len += n;
        p[len] = '\0';
        return true;
    }
};

// ---------- ZIP ----------
struct Entry {
    char *name = nullptr;      // UTF-8 文件名
    uint32_t comp_size = 0;
    uint32_t uncomp_size = 0;
    uint32_t local_off = 0;
    uint16_t method = 0;
};

struct Zip {
    FILE *f = nullptr;
    Entry *entries = nullptr;
    int count = 0;
    const Alloc *a = nullptr;

    ~Zip()
    {
        if (entries) {
            for (int i = 0; i < count; ++i) a->free_fn(entries[i].name);
            a->free_fn(entries);
        }
    }

    bool read_at(long off, void *dst, size_t n)
    {
        if (std::fseek(f, off, SEEK_SET) != 0) return false;
        return std::fread(dst, 1, n, f) == n;
    }

    // 从尾部找 EOCD（签名 0x06054b50），最多回看 64KB+22。
    bool find_eocd(uint8_t *eocd, long *file_size)
    {
        if (std::fseek(f, 0, SEEK_END) != 0) return false;
        long size = std::ftell(f);
        if (size < 22) return false;
        *file_size = size;
        const long back = size > (64 * 1024 + 22) ? (64 * 1024 + 22) : size;
        auto *buf = static_cast<uint8_t *>(a->malloc_fn(static_cast<size_t>(back)));
        if (!buf) return false;
        if (!read_at(size - back, buf, static_cast<size_t>(back))) {
            a->free_fn(buf);
            return false;
        }
        bool ok = false;
        for (long i = back - 22; i >= 0; --i) {
            if (buf[i] == 0x50 && buf[i + 1] == 0x4B &&
                buf[i + 2] == 0x05 && buf[i + 3] == 0x06) {
                std::memcpy(eocd, buf + i, 22);
                ok = true;
                break;
            }
        }
        a->free_fn(buf);
        return ok;
    }

    bool parse(char *diag, size_t diag_cap)
    {
        uint8_t eocd[22];
        long file_size = 0;
        if (!find_eocd(eocd, &file_size)) {
            diag_set(diag, diag_cap, "不是有效的 epub(zip)");
            return false;
        }
        const uint16_t total = rd16(eocd + 10);
        const uint32_t cd_size = rd32(eocd + 12);
        const uint32_t cd_off = rd32(eocd + 16);
        if (total == 0) {
            diag_set(diag, diag_cap, "epub 里没有文件");
            return false;
        }
        // 兼容 zip64 占位（0xFFFF），本设备 ebook 不会超过，简单拒绝。
        if (total == 0xFFFF || cd_off == 0xFFFFFFFFu) {
            diag_set(diag, diag_cap, "epub 太大，暂不支持");
            return false;
        }
        if (static_cast<uint64_t>(cd_off) + cd_size > static_cast<uint64_t>(file_size)) {
            diag_set(diag, diag_cap, "epub 目录损坏");
            return false;
        }
        auto *cd = static_cast<uint8_t *>(a->malloc_fn(cd_size ? cd_size : 1));
        if (!cd) {
            diag_set(diag, diag_cap, "内存不足");
            return false;
        }
        bool ok = false;
        do {
            if (!read_at(static_cast<long>(cd_off), cd, cd_size)) {
                diag_set(diag, diag_cap, "读取 epub 目录失败");
                break;
            }
            entries = static_cast<Entry *>(a->malloc_fn(sizeof(Entry) * total));
            if (!entries) {
                diag_set(diag, diag_cap, "内存不足");
                break;
            }
            std::memset(entries, 0, sizeof(Entry) * total);

            size_t pos = 0;
            for (uint16_t i = 0; i < total; ++i) {
                if (pos + 46 > cd_size || rd32(cd + pos) != 0x02014b50u) {
                    diag_set(diag, diag_cap, "epub 目录格式错误");
                    goto done;
                }
                const uint16_t method = rd16(cd + pos + 10);
                const uint32_t comp = rd32(cd + pos + 20);
                const uint32_t uncomp = rd32(cd + pos + 24);
                const uint16_t nlen = rd16(cd + pos + 28);
                const uint16_t elen = rd16(cd + pos + 30);
                const uint16_t clen = rd16(cd + pos + 32);
                const uint32_t loff = rd32(cd + pos + 42);
                if (pos + 46u + nlen + elen + clen > cd_size) {
                    diag_set(diag, diag_cap, "epub 目录格式错误");
                    goto done;
                }
                Entry &e = entries[count];
                e.name = static_cast<char *>(a->malloc_fn(nlen + 1));
                if (!e.name) {
                    diag_set(diag, diag_cap, "内存不足");
                    goto done;
                }
                std::memcpy(e.name, cd + pos + 46, nlen);
                e.name[nlen] = '\0';
                e.comp_size = comp;
                e.uncomp_size = uncomp;
                e.local_off = loff;
                e.method = method;
                ++count;
                pos += 46u + nlen + elen + clen;
            }
            ok = true;
        } while (false);

    done:
        a->free_fn(cd);
        return ok;
    }

    Entry *find(const char *name)
    {
        for (int i = 0; i < count; ++i)
            if (std::strcmp(entries[i].name, name) == 0) return &entries[i];
        return nullptr;
    }

    // 读出一个条目的内容（解压 stored/deflate），结果由 alloc 分配。
    bool read_entry(Entry *e, char **out, size_t *out_len, char *diag, size_t diag_cap)
    {
        *out = nullptr;
        *out_len = 0;
        uint8_t lh[30];
        if (!read_at(static_cast<long>(e->local_off), lh, 30)) {
            diag_set(diag, diag_cap, "读取 epub 文件失败");
            return false;
        }
        if (rd32(lh) != 0x04034b50u) {
            diag_set(diag, diag_cap, "epub 文件格式错误");
            return false;
        }
        const uint16_t nlen = rd16(lh + 26);
        const uint16_t elen = rd16(lh + 28);
        const long data_off = static_cast<long>(e->local_off) + 30 + nlen + elen;
        const size_t cap = e->uncomp_size ? e->uncomp_size : 1;
        auto *dst = static_cast<char *>(a->malloc_fn(cap + 1));
        if (!dst) {
            diag_set(diag, diag_cap, "内存不足");
            return false;
        }

        bool ok = false;
        if (e->method == 0) {  // stored
            if (static_cast<size_t>(std::fseek(f, data_off, SEEK_SET)) != 0 ||
                std::fread(dst, 1, e->comp_size, f) != e->comp_size) {
                diag_set(diag, diag_cap, "读取 epub 文件失败");
            } else {
                ok = true;
            }
        } else if (e->method == 8) {  // deflate
            if (!a->inflate) {
                diag_set(diag, diag_cap, "设备不支持这种压缩");
            } else {
                auto *src = static_cast<uint8_t *>(a->malloc_fn(e->comp_size ? e->comp_size : 1));
                if (!src) {
                    diag_set(diag, diag_cap, "内存不足");
                } else if (static_cast<size_t>(std::fseek(f, data_off, SEEK_SET)) != 0 ||
                           std::fread(src, 1, e->comp_size, f) != e->comp_size) {
                    diag_set(diag, diag_cap, "读取 epub 文件失败");
                } else {
                    const size_t n = a->inflate(dst, cap, src, e->comp_size, a->inflate_ctx);
                    if (n == 0) diag_set(diag, diag_cap, "epub 解压失败");
                    else { ok = true; }
                }
                if (src) a->free_fn(src);
            }
        } else {
            diag_set(diag, diag_cap, "epub 用了不支持的压缩方式");
        }

        if (!ok) { a->free_fn(dst); return false; }
        dst[cap] = '\0';
        *out = dst;
        *out_len = e->uncomp_size;
        return true;
    }
};

// ---------- 字符串工具 ----------
// 找子串（大小写敏感），返回起址或 nullptr。
const char *find_str(const char *s, const char *p)
{
    if (!s || !p || !*p) return nullptr;
    return std::strstr(s, p);
}

// 取属性值：从 attr 名开始，匹配 name="value" 或 name='value'。返回 new/ malloc。
char *attr_value(const char *xml, const char *name)
{
    const char *p = xml;
    while ((p = find_str(p, name)) != nullptr) {
        const char *q = p + std::strlen(name);
        while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') ++q;
        if (*q != '=') { ++p; continue; }
        ++q;
        while (*q == ' ' || *q == '\t') ++q;
        char quote = *q;
        if (quote != '"' && quote != '\'') { ++p; continue; }
        ++q;
        const char *end = std::strchr(q, quote);
        if (!end) return nullptr;
        const size_t n = static_cast<size_t>(end - q);
        char *v = static_cast<char *>(std::malloc(n + 1));
        if (!v) return nullptr;
        std::memcpy(v, q, n);
        v[n] = '\0';
        return v;
    }
    return nullptr;
}

// URL 解码 %XX，结果由 std::malloc 分配。
char *url_decode(const char *s)
{
    const size_t n = std::strlen(s);
    char *out = static_cast<char *>(std::malloc(n + 1));
    if (!out) return nullptr;
    size_t o = 0;
    for (size_t i = 0; i < n; ) {
        if (s[i] == '%' && i + 2 < n && isxdigit(static_cast<unsigned char>(s[i + 1])) &&
            isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            char hex[3] = {s[i + 1], s[i + 2], 0};
            out[o++] = static_cast<char>(strtol(hex, nullptr, 16));
            i += 3;
        } else {
            out[o++] = s[i++];
        }
    }
    out[o] = '\0';
    return out;
}

// 去掉 #fragment。
void strip_fragment(char *s)
{
    char *h = std::strchr(s, '#');
    if (h) *h = '\0';
}

// 相对路径解析：base 目录 + rel，规范化 . 与 ..。结果由 std::malloc 分配。
char *resolve_path(const char *base, const char *rel)
{
    char *dec = url_decode(rel);
    if (!dec) return nullptr;
    strip_fragment(dec);

    // 取 base 目录
    char dir[512] = {};
    const char *slash = std::strrchr(base, '/');
    if (slash) {
        const size_t d = static_cast<size_t>(slash - base);
        if (d < sizeof(dir)) { std::memcpy(dir, base, d); dir[d] = '\0'; }
    }

    // 手工拼接并规范化（避免引入 <string>，保持模块精简）
    const size_t need = std::strlen(dir) + 1 + std::strlen(dec) + 1;
    char *joined = static_cast<char *>(std::malloc(need + 1));
    if (!joined) { std::free(dec); return nullptr; }
    if (dir[0]) std::snprintf(joined, need + 1, "%s/%s", dir, dec);
    else std::snprintf(joined, need + 1, "%s", dec);
    std::free(dec);

    // 按 / 分段规范化
    char *out = static_cast<char *>(std::malloc(std::strlen(joined) + 2));
    if (!out) { std::free(joined); return nullptr; }
    size_t o = 0;
    char *tok = joined;
    while (*tok) {
        char *next = std::strchr(tok, '/');
        if (next) *next = '\0';
        if (*tok && std::strcmp(tok, ".") != 0) {
            if (std::strcmp(tok, "..") == 0) {
                // 退到上一个 /
                if (o > 0) {
                    while (o > 0 && out[o - 1] != '/') --o;
                    if (o > 0) --o;
                }
            } else {
                if (o > 0) out[o++] = '/';
                const size_t t = std::strlen(tok);
                std::memcpy(out + o, tok, t);
                o += t;
            }
        }
        if (!next) break;
        tok = next + 1;
    }
    out[o] = '\0';
    std::free(joined);
    return out;
}

// ---------- XHTML → 纯文本 ----------
void emit_utf8(uint32_t cp, Buf *line)
{
    char tmp[4];
    size_t n = 0;
    if (cp < 0x80) { tmp[n++] = static_cast<char>(cp); }
    else if (cp < 0x800) {
        tmp[n++] = static_cast<char>(0xC0 | (cp >> 6));
        tmp[n++] = static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        tmp[n++] = static_cast<char>(0xE0 | (cp >> 12));
        tmp[n++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        tmp[n++] = static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        tmp[n++] = static_cast<char>(0xF0 | (cp >> 18));
        tmp[n++] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        tmp[n++] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        tmp[n++] = static_cast<char>(0x80 | (cp & 0x3F));
    }
    line->append(tmp, n);
}

bool is_block_tag(const char *tag)
{
    static const char *const kB[] = {"p", "div", "h1", "h2", "h3", "h4", "h5", "h6",
                                     "li", "tr", "br", "blockquote", "pre", "section",
                                     "article", "td", "dt", "dd"};
    for (const char *b : kB) if (std::strcmp(tag, b) == 0) return true;
    return false;
}

bool is_skip_tag(const char *tag)
{
    static const char *const kS[] = {"script", "style", "svg", "image", "noscript", "head"};
    for (const char *s : kS) if (std::strcmp(tag, s) == 0) return true;
    return false;
}

bool is_void_media_tag(const char *tag)
{
    return std::strcmp(tag, "img") == 0;
}

struct EmitCtx {
    void (*append_line)(const char *, size_t, void *) = nullptr;
    void *user = nullptr;
    const Alloc *a = nullptr;
};

void flush_line(Buf *line, EmitCtx *ctx)
{
    // 去掉首尾空白
    size_t b = 0, e = line->len;
    while (b < e && line->p[b] == ' ') ++b;
    while (e > b && line->p[e - 1] == ' ') --e;
    if (e > b) ctx->append_line(line->p + b, e - b, ctx->user);
    line->len = 0;
    if (line->p) line->p[0] = '\0';
}

// 追加一个空白：若行尾已有空格或行为空则忽略。
void append_space(Buf *line)
{
    if (line->len > 0 && line->p[line->len - 1] != ' ') line->append(" ", 1);
}

} // namespace

bool xhtml_to_text(const char *html, size_t len,
                   void (*append_line)(const char *line, size_t len, void *ctx),
                   void *ctx)
{
    (void)len; // 输入保证 NUL 结尾
    Buf line;
    const Alloc local_alloc = {std::malloc, std::free, nullptr, nullptr, 0};
    line.a = &local_alloc;
    EmitCtx ectx;
    ectx.append_line = append_line;
    ectx.user = ctx;

    size_t i = 0;
    int skip_depth = 0;
    while (html[i]) {
        // 注释 / CDATA / 声明，整段跳过
        if (html[i] == '<' && html[i + 1] == '!' && html[i + 2] == '-' && html[i + 3] == '-') {
            const char *end = std::strstr(html + i + 4, "-->");
            i = end ? static_cast<size_t>(end - html) + 3 : std::strlen(html);
            continue;
        }
        if (html[i] == '<' && html[i + 1] == '?') {
            const char *end = std::strstr(html + i + 2, "?>");
            i = end ? static_cast<size_t>(end - html) + 2 : std::strlen(html);
            continue;
        }
        if (html[i] == '<' && html[i + 1] == '!') {
            const char *end = std::strchr(html + i + 2, '>');
            i = end ? static_cast<size_t>(end - html) + 1 : std::strlen(html);
            continue;
        }
        if (html[i] == '<') {
            const size_t start = i;
            ++i;
            bool closing = false;
            if (html[i] == '/') { closing = true; ++i; }
            size_t ts = i;
            while (html[i] && (isalnum(static_cast<unsigned char>(html[i])) || html[i] == ':')) ++i;
            size_t tl = i - ts;
            char tag[32] = {};
            if (tl < sizeof(tag)) { std::memcpy(tag, html + ts, tl); tag[tl] = '\0'; }
            // 跳到标签结尾 '>'（照顾属性值里的 '>' 少见，简单处理）
            while (html[i] && html[i] != '>') ++i;
            if (html[i] == '>') ++i;
            bool self_close = (i >= 2 && html[i - 2] == '/');

            if (skip_depth > 0) {
                if (closing && is_skip_tag(tag)) --skip_depth;
                else if (!closing && is_skip_tag(tag) && !self_close) ++skip_depth;
                continue;
            }
            if (!closing && is_skip_tag(tag)) {
                if (!self_close) ++skip_depth;
                flush_line(&line, &ectx);
                continue;
            }
            if (is_void_media_tag(tag)) continue;   // 图片，无文字
            if (is_block_tag(tag)) flush_line(&line, &ectx);
            (void)start;
            continue;
        }

        if (skip_depth > 0) { ++i; continue; }

        const unsigned char c = static_cast<unsigned char>(html[i]);
        if (c == '&') {
            // 实体解码
            const char *semi = std::strchr(html + i, ';');
            bool handled = false;
            if (semi && static_cast<size_t>(semi - (html + i)) <= 12) {
                // n 是实体名长度（& 与 ; 之间），ent 指向名字首字节
                const size_t n = static_cast<size_t>(semi - (html + i) - 1);
                const char *ent = html + i + 1;
                if (n == 4 && std::memcmp(ent, "nbsp", 4) == 0) { append_space(&line); handled = true; }
                else if (n == 3 && std::memcmp(ent, "amp", 3) == 0) { line.append("&", 1); handled = true; }
                else if (n == 2 && std::memcmp(ent, "lt", 2) == 0) { line.append("<", 1); handled = true; }
                else if (n == 2 && std::memcmp(ent, "gt", 2) == 0) { line.append(">", 1); handled = true; }
                else if (n == 4 && std::memcmp(ent, "quot", 4) == 0) { line.append("\"", 1); handled = true; }
                else if (n == 4 && std::memcmp(ent, "apos", 4) == 0) { line.append("'", 1); handled = true; }
                else if (n >= 2 && ent[0] == '#') {
                    uint32_t cp = 0;
                    bool numeric = false;
                    if (ent[1] == 'x' || ent[1] == 'X') {
                        numeric = n > 2;
                        for (size_t k = 2; k < n; ++k) {
                            char ch = static_cast<char>(tolower(static_cast<unsigned char>(ent[k])));
                            if (ch >= '0' && ch <= '9') cp = cp * 16 + static_cast<uint32_t>(ch - '0');
                            else if (ch >= 'a' && ch <= 'f') cp = cp * 16 + static_cast<uint32_t>(ch - 'a' + 10);
                            else { numeric = false; break; }
                        }
                    } else {
                        numeric = true;
                        for (size_t k = 1; k < n; ++k) {
                            if (ent[k] >= '0' && ent[k] <= '9') cp = cp * 10 + static_cast<uint32_t>(ent[k] - '0');
                            else { numeric = false; break; }
                        }
                    }
                    if (numeric && cp) { emit_utf8(cp, &line); handled = true; }
                }
                if (handled) { i = static_cast<size_t>(semi - html) + 1; continue; }
            }
            line.append("&", 1);
            ++i;
            continue;
        }

        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            append_space(&line);
            ++i;
            continue;
        }
        // 普通字节（含 UTF-8 多字节）直通
        line.append(reinterpret_cast<const char *>(&html[i]), 1);
        ++i;
    }
    flush_line(&line, &ectx);
    if (line.p) std::free(line.p);
    return true;
}

// ---------- 顶层提取 ----------
struct Ctx {
    Buf *buf;
    const Alloc *a;
};

void on_line(const char *line, size_t len, void *user)
{
    auto *ctx = static_cast<Ctx *>(user);
    (void)ctx->a;
    ctx->buf->append(line, len);
    ctx->buf->append("\n", 1);
}

bool extract(const char *path, const Alloc &alloc,
             ExtractResult *out, char *diag, size_t diag_cap)
{
    out->text = nullptr;
    out->len = 0;
    diag_set(diag, diag_cap, "");

    char opf_path[512] = {};
    FILE *f = std::fopen(path, "rb");
    if (!f) { diag_set(diag, diag_cap, "打开 epub 失败"); return false; }

    Zip zip;
    zip.f = f;
    zip.a = &alloc;
    bool ok = zip.parse(diag, diag_cap);
    if (!ok) { std::fclose(f); return false; }

    // 1) container.xml → OPF 路径
    char *container = nullptr;
    size_t container_len = 0;
    Entry *ce = zip.find("META-INF/container.xml");
    if (ce && zip.read_entry(ce, &container, &container_len, diag, diag_cap)) {
        char *opf = attr_value(container, "full-path");
        if (opf) {
            char *dec = url_decode(opf);
            std::free(opf);
            if (dec) { strip_fragment(dec); }
            if (dec) {
                // 用 OPF 路径重新定位 spine（见下）
                std::snprintf(opf_path, sizeof(opf_path), "%s", dec);
                std::free(dec);
            }
        }
    }
    if (container) alloc.free_fn(container);

    if (!opf_path[0]) {
        // 没有 container.xml，尝试常见默认路径
        if (zip.find("OEBPS/content.opf")) std::snprintf(opf_path, sizeof(opf_path), "%s", "OEBPS/content.opf");
        else if (zip.find("content.opf")) std::snprintf(opf_path, sizeof(opf_path), "%s", "content.opf");
    }
    Buf text;
    text.a = &alloc;
    Ctx ctx{&text, &alloc};

    char *opf = nullptr;
    size_t opf_len = 0;
    int chapters = 0;
    struct MItem { char id[64]; char href[256]; };
    const int kMaxItems = 256;
    MItem *items = static_cast<MItem *>(std::malloc(sizeof(MItem) * kMaxItems));
    int item_count = 0;

    // 2) 有 OPF 时按 manifest + spine 顺序；没有则稍后按 zip 顺序回退
    bool have_opf = opf_path[0] != '\0';
    if (have_opf) {
        Entry *oe = zip.find(opf_path);
        if (!oe || !zip.read_entry(oe, &opf, &opf_len, diag, diag_cap)) {
            have_opf = false;   // 书目读取失败，走回退
        }
    }
    if (!items) {
        diag_set(diag, diag_cap, "内存不足");
        if (opf) alloc.free_fn(opf);
        std::fclose(f);
        return false;
    }

    if (have_opf && opf) {
        // 解析 manifest：<item id=".." href=".." media-type="application/xhtml+xml"/>
        const char *p = opf;
        while (item_count < kMaxItems && (p = find_str(p, "<item ")) != nullptr) {
            const char *end = std::strchr(p, '>');
            if (!end) break;
            const size_t seg = static_cast<size_t>(end - p);
            char *segbuf = static_cast<char *>(std::malloc(seg + 1));
            if (!segbuf) break;
            std::memcpy(segbuf, p, seg);
            segbuf[seg] = '\0';
            char *id = attr_value(segbuf, "id");
            char *href = attr_value(segbuf, "href");
            char *mt = attr_value(segbuf, "media-type");
            bool xhtml = mt && (std::strstr(mt, "xhtml") || std::strcmp(mt, "text/html") == 0);
            if (id && href && xhtml && item_count < kMaxItems) {
                MItem &mi = items[item_count];
                std::snprintf(mi.id, sizeof(mi.id), "%s", id);
                std::snprintf(mi.href, sizeof(mi.href), "%s", href);
                ++item_count;
            }
            std::free(id); std::free(href); std::free(mt);
            std::free(segbuf);
            p = end + 1;
        }

        // 解析 spine：<itemref idref=".."/>，按出现顺序输出
        const char *sp = opf;
        while ((sp = find_str(sp, "<itemref")) != nullptr) {
            const char *end = std::strchr(sp, '>');
            if (!end) break;
            const size_t seg = static_cast<size_t>(end - sp);
            char *segbuf = static_cast<char *>(std::malloc(seg + 1));
            if (!segbuf) break;
            std::memcpy(segbuf, sp, seg);
            segbuf[seg] = '\0';
            char *idref = attr_value(segbuf, "idref");
            if (idref) {
                for (int k = 0; k < item_count; ++k) {
                    if (std::strcmp(items[k].id, idref) == 0) {
                        char *full = resolve_path(opf_path, items[k].href);
                        if (full) {
                            Entry *ch = zip.find(full);
                            if (ch) {
                                char *html = nullptr;
                                size_t html_len = 0;
                                if (zip.read_entry(ch, &html, &html_len, diag, diag_cap)) {
                                    xhtml_to_text(html, html_len, on_line, &ctx);
                                    alloc.free_fn(html);
                                    ++chapters;
                                }
                            }
                            std::free(full);
                        }
                        break;
                    }
                }
                std::free(idref);
            }
            std::free(segbuf);
            sp = end + 1;
        }
    }

    // 没有 spine 命中时，退回：按 zip 顺序取所有 xhtml
    if (chapters == 0) {
        for (int i = 0; i < zip.count; ++i) {
            Entry *e = &zip.entries[i];
            const char *n = e->name;
            size_t nl = std::strlen(n);
            if (nl >= 6 && (std::strcmp(n + nl - 6, ".xhtml") == 0 ||
                            std::strcmp(n + nl - 5, ".html") == 0)) {
                char *html = nullptr;
                size_t html_len = 0;
                if (zip.read_entry(e, &html, &html_len, diag, diag_cap)) {
                    xhtml_to_text(html, html_len, on_line, &ctx);
                    alloc.free_fn(html);
                    ++chapters;
                }
            }
        }
    }
    std::free(items);

    if (chapters == 0 || text.len == 0) {
        if (text.p) alloc.free_fn(text.p);
        diag_set(diag, diag_cap, "epub 里没有可显示的文字");
        alloc.free_fn(opf);
        std::fclose(f);
        return false;
    }
    if (alloc.max_text && text.len > alloc.max_text) {
        // 截断到上限，保证 PSRAM 不被超大 epub 吃掉
        text.len = alloc.max_text;
        text.p[text.len] = '\0';
    }

    alloc.free_fn(opf);
    std::fclose(f);
    out->text = text.p;
    out->len = text.len;
    diag_set(diag, diag_cap, "ok");
    return true;
}

} // namespace book_epub
