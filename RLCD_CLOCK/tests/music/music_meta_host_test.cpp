// 主机侧测试：验证 music_meta 的标签解码与时长计算。
// 编译：g++ -std=c++17 -I ../../main/music ../../main/music/music_meta.cpp music_meta_host_test.cpp
#include "music_meta.h"

#include <cstdio>
#include <cstring>
#include <string>

namespace {

int g_fail = 0;

void check_str(const char *what, const std::string &got, const std::string &want)
{
    if (got == want) {
        std::printf("  ok   %-22s = %s\n", what, got.c_str());
    } else {
        std::printf("  FAIL %-22s = %s (want %s)\n", what, got.c_str(), want.c_str());
        ++g_fail;
    }
}

void check_range(const char *what, uint32_t got, uint32_t lo, uint32_t hi)
{
    if (got >= lo && got <= hi) {
        std::printf("  ok   %-22s = %u ms\n", what, got);
    } else {
        std::printf("  FAIL %-22s = %u ms (want %u..%u)\n", what, got, lo, hi);
        ++g_fail;
    }
}

std::string run(const char *file, int fmt)
{
    const std::string path = std::string("samples/") + file;
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) {
        std::printf("  FAIL open %s\n", path.c_str());
        ++g_fail;
        return {};
    }
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);

    MusicMeta m = {};
    const bool ok = music_meta_parse(f, size, fmt, &m);
    std::fclose(f);
    std::printf("[%s] parse=%d size=%ld\n", file, ok ? 1 : 0, size);
    if (!ok) ++g_fail;
    check_range("duration", m.duration_ms, 1, 10000000);
    return m.title + std::string("\x1f") + m.artist + std::string("\x1f") + m.album;
}

void split3(const std::string &s, std::string &a, std::string &b, std::string &c)
{
    const size_t p1 = s.find('\x1f');
    const size_t p2 = s.find('\x1f', p1 + 1);
    a = s.substr(0, p1);
    b = s.substr(p1 + 1, p2 - p1 - 1);
    c = s.substr(p2 + 1);
}

}  // namespace

int main()
{
    std::string t, ar, al;

    split3(run("id3v23_utf16.mp3", MUSIC_META_MP3), t, ar, al);
    check_str("title", t, "晴天");
    check_str("artist", ar, "周杰伦");
    check_str("album", al, "叶惠美");

    {
        FILE *f = std::fopen("samples/id3v23_utf16.mp3", "rb");
        std::fseek(f, 0, SEEK_END);
        const long size = std::ftell(f);
        MusicMeta m = {};
        music_meta_parse(f, size, MUSIC_META_MP3, &m);
        std::fclose(f);
        check_range("dura (Xing 1000 帧)", m.duration_ms, 26100, 26140);
    }

    split3(run("id3v24_utf8.mp3", MUSIC_META_MP3), t, ar, al);
    check_str("v24 title", t, "夜行集");
    check_str("v24 artist", ar, "Neon Echo");

    split3(run("id3v1_gbk.mp3", MUSIC_META_MP3), t, ar, al);
    check_str("v1 title(gbk)", t, "晴天");
    check_str("v1 artist(gbk)", ar, "周杰伦");

    split3(run("m4a_moov_tail.m4a", MUSIC_META_M4A), t, ar, al);
    check_str("m4a title", t, "晴天");
    check_str("m4a artist", ar, "周杰伦");
    check_str("m4a album", al, "叶惠美");

    {
        FILE *f = std::fopen("samples/m4a_moov_tail.m4a", "rb");
        std::fseek(f, 0, SEEK_END);
        const long size = std::ftell(f);
        MusicMeta m = {};
        music_meta_parse(f, size, MUSIC_META_M4A, &m);
        std::fclose(f);
        check_range("m4a duration", m.duration_ms, 179000, 181000);
    }

    run("wav_16k.wav", MUSIC_META_WAV);
    {
        FILE *f = std::fopen("samples/wav_16k.wav", "rb");
        std::fseek(f, 0, SEEK_END);
        const long size = std::ftell(f);
        MusicMeta m = {};
        music_meta_parse(f, size, MUSIC_META_WAV, &m);
        std::fclose(f);
        check_range("wav duration", m.duration_ms, 2990, 3010);
    }

    run("aac_adts.aac", MUSIC_META_AAC);
    {
        FILE *f = std::fopen("samples/aac_adts.aac", "rb");
        std::fseek(f, 0, SEEK_END);
        const long size = std::ftell(f);
        MusicMeta m = {};
        music_meta_parse(f, size, MUSIC_META_AAC, &m);
        std::fclose(f);
        check_range("aac duration", m.duration_ms, 2300, 2340);
    }

    std::printf("\n%s (%d failures)\n", g_fail ? "FAILED" : "PASSED", g_fail);
    return g_fail ? 1 : 0;
}
