// 边界验证：无 spine 回退、损坏文件拒绝、输出上限截断。
#include "book_epub.h"
#include <zlib.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static size_t zi(void *out, size_t cap, const void *in, size_t n, void *)
{
    z_stream z; std::memset(&z, 0, sizeof(z));
    if (inflateInit2(&z, -15) != Z_OK) return 0;
    z.next_in = (Bytef *)const_cast<void *>(in); z.avail_in = (uInt)n;
    z.next_out = (Bytef *)out; z.avail_out = (uInt)cap;
    int r = inflate(&z, Z_FINISH);
    size_t w = (size_t)z.total_out; inflateEnd(&z);
    return (r == Z_STREAM_END || r == Z_OK) ? w : 0;
}

static book_epub::Alloc make_alloc(size_t max_text = 0)
{
    book_epub::Alloc a;
    a.malloc_fn = std::malloc; a.free_fn = std::free;
    a.inflate = zi; a.inflate_ctx = nullptr; a.max_text = max_text;
    return a;
}

int fails = 0;
void check(bool c, const char *m) { if (!c) { std::printf("FAIL: %s\n", m); ++fails; } }

int main()
{
    char diag[96] = {};
    book_epub::ExtractResult r;

    // 1) 无 container/opf/spine：按 zip 顺序回退取 xhtml/html
    auto a1 = make_alloc();
    bool ok1 = book_epub::extract("nos spine.epub", a1, &r, diag, sizeof(diag));
    check(ok1, "无 spine 样本应能回退提取");
    if (ok1) {
        std::string t(r.text, r.len);
        check(t.find("裸书章节") != std::string::npos, "应含 a.xhtml 正文");
        check(t.find("b 章节内容") != std::string::npos, "应含 b.html 正文");
        check(t.find("ignore.jpg") == std::string::npos, "不应把图片名当正文");
        a1.free_fn(r.text);
    }

    // 2) 损坏文件应明确失败并给出原因
    auto a2 = make_alloc();
    bool ok2 = book_epub::extract("corrupt.epub", a2, &r, diag, sizeof(diag));
    check(!ok2, "损坏文件应拒绝");
    check(diag[0] != '\0', "损坏文件应写诊断原因");
    std::printf("corrupt diag: %s\n", diag);

    // 3) 输出上限截断
    auto a3 = make_alloc(20);
    bool ok3 = book_epub::extract("sample.epub", a3, &r, diag, sizeof(diag));
    check(ok3, "带上限提取应成功");
    if (ok3) {
        check(r.len <= 20, "输出不应超过上限");
        std::printf("truncated len=%u text=[%s]\n", (unsigned)r.len, r.text);
        a3.free_fn(r.text);
    }

    if (!fails) std::printf("EDGE ALL PASS\n");
    else std::printf("%d EDGE FAIL\n", fails);
    return fails ? 1 : 0;
}
