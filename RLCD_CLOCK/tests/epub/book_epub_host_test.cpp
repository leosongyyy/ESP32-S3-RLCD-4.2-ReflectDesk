// 主机验证 epub 纯文字提取：用 zlib 注入 inflate，提取 sample.epub，
// 与 sample_expected.txt（由 Python 标准库 html.parser 独立生成）逐行比对。
// 编译：g++ -std=c++17 -I../../main/book book_epub.cpp book_epub_host_test.cpp -lz -o t && ./t
#include "book_epub.h"

#include <zlib.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

size_t zlib_inflate(void *out, size_t out_cap, const void *in, size_t in_len, void *ctx)
{
    (void)ctx;
    z_stream zs;
    std::memset(&zs, 0, sizeof(zs));
    // epub 的 deflate 是 raw deflate（zip 格式），窗口 -15
    if (inflateInit2(&zs, -15) != Z_OK) return 0;
    zs.next_in = reinterpret_cast<Bytef *>(const_cast<void *>(in));
    zs.avail_in = static_cast<uInt>(in_len);
    zs.next_out = reinterpret_cast<Bytef *>(out);
    zs.avail_out = static_cast<uInt>(out_cap);
    int r = inflate(&zs, Z_FINISH);
    size_t written = static_cast<size_t>(zs.total_out);
    inflateEnd(&zs);
    if (r != Z_STREAM_END && r != Z_OK) return 0;
    return written;
}

std::string read_file(const char *path)
{
    FILE *f = std::fopen(path, "rb");
    if (!f) return {};
    std::string s;
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) s.append(buf, n);
    std::fclose(f);
    return s;
}

std::vector<std::string> split_lines(const std::string &s)
{
    std::vector<std::string> out;
    size_t start = 0;
    for (size_t i = 0; i <= s.size(); ++i) {
        if (i == s.size() || s[i] == '\n') {
            std::string line = s.substr(start, i - start);
            // 参考文本按 strip 处理过，这里同样去首尾空白
            size_t b = 0, e = line.size();
            while (b < e && (line[b] == ' ' || line[b] == '\r')) ++b;
            while (e > b && (line[e - 1] == ' ' || line[e - 1] == '\r')) --e;
            if (e > b) out.push_back(line.substr(b, e - b));
            start = i + 1;
        }
    }
    return out;
}

int g_fail = 0;
void check(bool cond, const char *msg)
{
    if (!cond) { std::printf("FAIL: %s\n", msg); ++g_fail; }
}

} // namespace

int main(int argc, char **argv)
{
    const char *epub = argc > 1 ? argv[1] : "sample.epub";
    const char *expected = argc > 2 ? argv[2] : "sample_expected.txt";

    book_epub::Alloc alloc;
    alloc.malloc_fn = std::malloc;
    alloc.free_fn = std::free;
    alloc.inflate = zlib_inflate;
    alloc.inflate_ctx = nullptr;
    alloc.max_text = 2 * 1024 * 1024;

    char diag[96] = {};
    book_epub::ExtractResult res;
    bool ok = book_epub::extract(epub, alloc, &res, diag, sizeof(diag));
    check(ok, "extract 应成功");
    if (!ok) {
        std::printf("diag: %s\n", diag);
        return 1;
    }

    std::string got(res.text, res.len);
    std::printf("=== 提取文本 (%u 字节) ===\n%s\n", static_cast<unsigned>(res.len), res.text);

    // 图片 / 脚本 / 样式 / 标签绝不能出现（正文里有合法的 <尖括号> 字面文字，故查具体标签）
    check(got.find("<p") == std::string::npos && got.find("</") == std::string::npos &&
          got.find("<img") == std::string::npos && got.find("<div") == std::string::npos,
          "不应残留 XHTML 标签");
    check(got.find("var x") == std::string::npos, "不应残留脚本");
    check(got.find("body{color:red}") == std::string::npos, "不应残留样式");
    check(got.find("这是图片替代文字不应显示") == std::string::npos, "不应有图片替代文字");
    check(got.find("这段 svg 文字不应显示") == std::string::npos, "不应有 svg 文字");
    check(got.find("chapter%203") == std::string::npos, "路径 URL 编码应解码");
    check(got.find("&#") == std::string::npos, "数字实体应解码");

    // 实体解码结果
    check(got.find("Hello & welcome") != std::string::npos, "应将 &amp; 解为 &");
    check(got.find("中文实体和中文数字实体") != std::string::npos, "应解码 &#x4E2D; 与 &#20013;");
    check(got.find("尾章话完") != std::string::npos, "应解码连续中文数字实体");
    check(got.find("<尖括号>") != std::string::npos, "应解码 &lt; &gt;");

    // spine 顺序：chapter1 在 chapter2 前，chapter2 在 chapter3 前
    size_t p1 = got.find("第一章 起风了");
    size_t p2 = got.find("第二章 未名");
    size_t p3 = got.find("第三章 终章");
    check(p1 != std::string::npos && p2 != std::string::npos && p3 != std::string::npos,
          "三章都应存在");
    check(p1 < p2 && p2 < p3, "应按 spine 顺序排列，而非 zip 顺序");

    // 与参考文本逐行比对（参考由 Python 标准库独立产出）
    auto want = split_lines(read_file(expected));
    auto have = split_lines(got);
    check(have.size() == want.size(), "行数应与参考一致");
    size_t n = have.size() < want.size() ? have.size() : want.size();
    for (size_t i = 0; i < n; ++i) {
        if (have[i] != want[i]) {
            std::printf("LINE %zu differ:\n  got : %s\n  want: %s\n", i,
                        have[i].c_str(), want[i].c_str());
            ++g_fail;
        }
    }

    alloc.free_fn(res.text);
    if (g_fail == 0) std::printf("ALL PASS\n");
    else std::printf("%d CHECK(S) FAILED\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}
