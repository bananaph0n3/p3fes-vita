// Host test for the parts of the HD pictures that need no game: the hash and the letter hash against numbers from tools/hd/hd_pack.py, LZ4 against
// the lz4 package and the colours of a letter. Build as p3fes_native_frames_test.cpp says.
#include "../p3fes_hd_textures.cpp"

#include <vector>
#include <cmath>

namespace hd = p3fes_hd_textures;
using p3fes::native_renderer::HdMemory;
using p3fes::native_renderer::TextureData;
static int bad = 0;
static void check(bool good, const char *what) { if (!good) ++bad, std::printf("wrong: %s\n", what); }


static void unpackBlock(const std::uint8_t *b, int (&out)[16][4])
{
    int alpha[8] = {b[0], b[1]};
    for (int k = 1; k < 7; ++k) alpha[k + 1] = ((7 - k) * b[0] + k * b[1]) / 7;
    std::uint64_t bits = 0u;
    for (int i = 0; i < 6; ++i) bits |= std::uint64_t(b[2 + i]) << (8 * i);
    std::uint16_t end[2];
    std::uint32_t steps;
    std::memcpy(end, b + 8, 4u);
    std::memcpy(&steps, b + 12, 4u);
    int c[4][3];
    for (int e = 0; e < 2; ++e) c[e][0] = hd::level(5, end[e] >> 11), c[e][1] = hd::level(6, end[e] >> 5 & 63), c[e][2] = hd::level(5, end[e] & 31);
    for (int k = 0; k < 3; ++k) c[2][k] = (2 * c[0][k] + c[1][k]) / 3, c[3][k] = (c[0][k] + 2 * c[1][k]) / 3;
    for (int i = 0; i < 16; ++i)
    {
        for (int k = 0; k < 3; ++k) out[i][k] = c[steps >> (2 * i) & 3][k];
        out[i][3] = alpha[bits >> (3 * i) & 7];
    }
}

int main()
{
    struct { std::uint32_t width, height; std::uint64_t wanted; } cases[] = {{1u, 1u, 0xA65A1019E260A9A6ull}, {3u, 5u, 0x6076F4874111B550ull}, {32u, 32u, 0x81046C7BD521673Bull}, {256u, 128u, 0x13E4F8C044A75FBDull}, {640u, 448u, 0xEF72BBD178906C47ull}};
    for (const auto &c : cases)
    {
        std::vector<std::uint8_t> texels(c.width * c.height * 4u);
        for (std::size_t i = 0u; i < texels.size(); ++i)
            texels[i] = static_cast<std::uint8_t>(i * 7u + (i >> 8u) * 13u + c.width);
        check(hd::hash(c.width, c.height, texels.data()) == c.wanted, "hash");
    }

    // LZ4: 700 bytes of a pattern, 300 zeros, a word 40 times, 90 random bytes, 700 sevens
    const std::uint8_t packed[] = {17,0,1,0,243,42,1,1,2,2,3,3,4,5,6,7,8,9,10,11,12,13,15,0,2,3,5,6,8,10,12,14,0,2,4,6,8,10,13,15,2,4,7,9,12,15,2,5,8,11,14,1,4,7,11,14,2,5,9,12,0,4,8,4,0,245,40,9,13,2,6,11,15,4,9,14,3,8,13,2,7,12,1,7,12,2,7,13,2,8,14,4,10,0,6,12,2,8,14,5,11,2,8,15,5,12,3,10,1,8,15,6,13,4,11,3,10,2,9,1,8,0,2,0,243,42,1,9,2,10,3,11,4,13,6,15,8,1,10,3,12,5,15,8,2,11,5,14,8,2,12,6,0,10,4,14,8,2,13,7,2,12,7,1,12,7,2,13,8,3,14,9,4,15,11,6,2,13,9,4,0,12,8,4,0,242,38,9,5,2,14,11,7,4,1,14,11,8,5,2,15,12,9,7,4,2,15,13,10,8,6,4,2,0,14,12,10,8,6,5,3,2,0,15,13,12,11,10,9,8,7,6,5,4,3,3,2,2,1,1,251,0,15,0,1,255,170,15,1,0,255,25,127,112,101,114,115,111,110,97,7,0,254,255,76,121,66,189,242,33,6,240,132,119,98,240,243,203,77,118,77,199,7,32,81,21,154,15,137,242,198,218,202,227,68,187,49,18,69,253,111,132,223,154,215,197,179,208,118,172,14,143,83,167,53,108,136,145,63,32,246,247,45,176,34,210,77,10,150,218,212,60,22,23,193,169,142,120,18,158,3,39,55,16,101,208,149,134,79,21,173,160,184,70,193,7,1,0,255,255,165,80,7,7,7,7,7};
    std::vector<std::uint8_t> plain(2070u);
    check(hd::unpackLz4(packed, sizeof packed, plain.data(), plain.size()), "lz4");
    bool same = true;
    for (int i = 0; i < 700; ++i) same &= plain[i] == ((i * i >> 5) & 15);
    for (int i = 700; i < 1000; ++i) same &= plain[i] == 0;
    for (int i = 0; i < 280; ++i) same &= plain[1000 + i] == "persona"[i % 7];
    for (int i = 1370; i < 2070; ++i) same &= plain[i] == 7;
    check(same, "lz4 bytes");
    check(!hd::unpackLz4(packed, sizeof packed - 1u, plain.data(), plain.size()), "lz4 cut off");
    check(!hd::unpackLz4(packed, sizeof packed, plain.data(), plain.size() - 1u), "lz4 too long");
    for (std::size_t i = 0u; i < sizeof packed; ++i) // damaged data must not write outside (run with -fsanitize=address)
    {
        std::vector<std::uint8_t> broken(packed, packed + sizeof packed);
        broken[i] ^= 0xFFu;
        std::vector<std::uint8_t> to(2070u);
        hd::unpackLz4(broken.data(), broken.size(), to.data(), to.size());
    }

    // A ring in 16 steps, coloured with a palette from transparent over dark to light; the shape is the same ring, exactly twice as large.
    TextureData letter;
    letter.width = letter.height = 16u;
    letter.rgba.resize(1024u);
    std::vector<std::uint8_t> shape(40u * 40u);
    int step[16][16];
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x)
        {
            const double d = std::sqrt((x - 7.5) * (x - 7.5) + (y - 7.5) * (y - 7.5));
            const int s = step[y][x] = std::min(15, std::max(0, static_cast<int>(15.0 - std::fabs(d - 5.0) * 7.0)));
            const std::uint8_t c[4] = {std::uint8_t(40 + s * 13), std::uint8_t(30 + s * 14), std::uint8_t(60 + s * 12), std::uint8_t(s * 17)};
            std::memcpy(&letter.rgba[(y * 16 + x) * 4], c, 4u);
            for (int i = 0; i < 4; ++i)
                shape[(4 + 2 * y + i / 2) * 40 + 4 + 2 * x + i % 2] = std::uint8_t(s * 17);
        }
    std::uint64_t key = 0u;
    check(hd::letterHash(letter, key) && key == 0x792D4EB0AA04B58Aull, "letter hash");
    const std::vector<std::uint8_t> blocks = hd::colourLetter(letter, shape.data());
    check(blocks.size() == 1600u, "size of a letter");
    int most = 0;
    for (int y = 0; y < 40 && blocks.size() == 1600u; ++y)
        for (int x = 0; x < 40; ++x)
        {
            int texel[16][4];
            unpackBlock(&blocks[(y / 4 * 10 + x / 4) * 16], texel);
            const int *got = texel[y % 4 * 4 + x % 4], s = y >= 4 && y < 36 && x >= 4 && x < 36 ? step[(y - 4) / 2][(x - 4) / 2] : 0;
            most = std::max(most, std::abs(got[3] - s * 17));
            if (s >= 2)
                most = std::max({most, std::abs(got[0] - (40 + s * 13)), std::abs(got[1] - (30 + s * 14)), std::abs(got[2] - (60 + s * 12))});
        }
    std::printf("letter: largest error %d of 255\n", most);
    check(most <= 26, "colours of a letter");
    // One colour must come out as it is, within a step or two; two shades must not drift away from the originals.
    int offOne = 0, offTwo = 0;
    for (int v = 0; v < 256; ++v)
    {
        hd::Colour t[16];
        std::uint8_t block[16];
        int texel[16][4];
        for (int i = 0; i < 16; ++i)
            t[i] = {{std::uint8_t(v), std::uint8_t(255 - v), std::uint8_t(v * 7), std::uint8_t(i % 3 ? 255 : 90)}};
        hd::encodeBlock(t, block);
        unpackBlock(block, texel);
        for (int i = 0; i < 16; ++i)
            for (int k = 0; k < 3; ++k)
                offOne = std::max(offOne, std::abs(texel[i][k] - t[i].c[k]));
        for (int i = 8; i < 16; ++i)
            t[i] = {{std::uint8_t(v / 2), std::uint8_t(v / 3), std::uint8_t(v / 4), 255u}};
        hd::encodeBlock(t, block);
        unpackBlock(block, texel);
        for (int i = 0; i < 16; ++i)
            for (int k = 0; k < 3; ++k)
                offTwo = std::max(offTwo, std::abs(texel[i][k] - t[i].c[k]));
    }
    std::printf("one colour: off by %d at most, two colours: %d\n", offOne, offTwo);
    check(offOne <= 2 && offTwo <= 5, "colours of a block");
    // A faint edge where the shape is empty, and a background texel where it is not: the background must stay empty.
    const std::uint8_t faint[4] = {99u, 99u, 99u, 17u};
    std::memcpy(&letter.rgba[(1 * 16 + 1) * 4], faint, 4u);
    for (int i = 0; i < 4; ++i)
        shape[(4 + 2 * 1 + i / 2) * 40 + 4 + 2 * 14 + i % 2] = 17u;
    const std::vector<std::uint8_t> edged = hd::colourLetter(letter, shape.data());
    int behind[16][4];
    unpackBlock(&edged[0], behind);
    check(behind[0][3] == 0, "background of a letter");
    std::printf(bad ? "FAILED\n" : "PASS\n");
    return bad;
}
