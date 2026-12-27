// Host: link p3fes_adx_stream.cpp. Arguments: DATA.CVM, ffmpeg, private work directory.
#include "../p3fes_voices.h"
#include <cassert>
#include <fstream>
#include <filesystem>
#include <iostream>

namespace p3fes_native_bgm::detail { std::mutex ambienceMutex; }
using namespace p3fes_native_bgm::detail;
namespace fs = std::filesystem;
int main(int argc, char **argv)
{
    if (argc != 4) return 2;
    VoiceArchives archives(argv[1]);
    auto locator = CvmFileLocator::shared(argv[1]);
    assert(locator);
    std::ifstream data(argv[1], std::ios::binary);
    std::string temp = (fs::path(argv[3]) / "reference.adx").string();
    std::string raw = temp + ".pcm";
    uint64_t compared = 0;
    for (const char *name : {"V450001.AFS", "V451001.AFS", "V452001.AFS"})
    {
        uint64_t offset, size;
        assert(locator->find(name, offset, size));
        for (unsigned id = 0; id < 70; ++id)
        {
            uint32_t entry[2];
            data.seekg(offset + 8 + id * 8);
            data.read(reinterpret_cast<char *>(entry), 8);
            data.seekg(offset + entry[0]);
            std::vector<char> bytes(entry[1]);
            data.read(bytes.data(), bytes.size());
            assert(data);
            std::ofstream(temp, std::ios::binary).write(bytes.data(), bytes.size());
            auto cmd = std::string("\"") + argv[2] + "\" -y -v error -i \"" + temp +
                       "\" -f s16le -acodec pcm_s16le \"" + raw + "\"";
#ifdef _WIN32
            cmd = "\"" + cmd + "\"";
#endif
            assert(std::system(cmd.c_str()) == 0);
            AdxStreamReader reader;
            assert(archives.open(reader, name, id, false));
            assert(reader.sourceChannels() == 1 && reader.sourceSampleRate() == 24000);
            auto frames = uint32_t(reader.sourceFrames());
            std::vector<int16_t> reference(frames), decoded(frames*2);
            assert(std::ifstream(raw, std::ios::binary).read(reinterpret_cast<char *>(reference.data()), frames*2));
            uint32_t got;
            bool eof;
            assert(reader.readFrames(decoded.data(), frames, got, eof) && got == frames && eof);
            for (unsigned f = 0; f < frames; ++f)
                assert(reference[f] == decoded[2*f] && reference[f] == decoded[2*f+1]);
            AdxStreamReader memory, resampled;
            std::vector<uint8_t> bank(16);
            bank[7] = 1;
            bank[11] = 16;
            bank.insert(bank.end(), bytes.begin(), bytes.end());
            assert(copyMemoryLine(bank.data(), bank.size(), 1).empty());
            assert(copyMemoryLine(bank.data(), 24, 0).empty());
            auto copy = copyMemoryLine(bank.data(), bank.size(), 0);
            bank[16+19] = 8;
            assert(copyMemoryLine(bank.data(), bank.size(), 0).empty());
            std::fill(bank.begin(), bank.end(), 0);
            assert(memory.openMemory(copy.data(), copy.size()));
            assert(archives.open(resampled, name, id));
            std::vector<int16_t> first(2048), second(2048);
            do
            {
                uint32_t other;
                bool done;
                assert(memory.readFrames(first.data(), 1024, got, eof));
                assert(resampled.readFrames(second.data(), 1024, other, done));
                assert(got == other && eof == done && first == second);
            } while (!eof);
            compared += frames;
            fs::remove(temp);
            fs::remove(raw);
        }
    }
    Voice a, b;
    for (Voice *v : {&a,&b})
    {
        AdxStreamReader reader;
        assert(archives.open(reader, "V450001.AFS", v == &a ? 1 : 2));
        uint32_t count = reader.metadata().totalFrames, got;
        assert(count == reader.sourceFrames()*2);
        v->pcm.resize(count*2);
        bool eof;
        assert(reader.readFrames(v->pcm.data(), count, got, eof) && got == count && eof);
    }
    AdxStreamReader backing;
    assert(backing.open((fs::path(argv[1]).parent_path() / "BGM.CVM").string(), "27.ADX"));
    std::vector<int16_t> music(2048);
    uint32_t read;
    bool atEnd;
    for (int i = 0; i < 48; ++i)
        assert(backing.readFrames(music.data(), 1024, read, atEnd) && read == 1024);
    assert(std::any_of(music.begin(), music.end(), [](int16_t s) { return s != 0; }));
    // Start on a block where both lines contribute, past any leading silence.
    size_t offset = 0;
    for (;; offset += music.size())
    {
        auto audible = [&](const Voice &v) {
            assert(offset + music.size() <= v.pcm.size());
            auto begin = v.pcm.begin() + offset;
            return std::any_of(begin, begin + music.size(), [](int16_t s) { return std::abs(int(s)) > 100; });
        };
        if (audible(a) && audible(b)) break;
    }
    a.gain.position = b.gain.position = offset / 2;
    auto expected = music;
    for (unsigned j = 0; j < music.size(); ++j)
        for (Voice *v : {&a, &b})
            expected[j] = std::clamp(int(expected[j]) + v->pcm[offset + j], -32768, 32767);
    a.mix(music.data(), 1024);
    b.mix(music.data(), 1024);
    assert(music == expected);
    a.gain.paused = true;
    a.mix(music.data(), 1024);
    assert(a.gain.position == offset/2 + 1024);
    a.gain.paused = false;
    a.stop(128);
    a.mix(music.data(), 1024);
    assert(a.active() && a.gain.position == offset/2 + 1152);
    a.mix(music.data(), 1024);
    assert(!a.active() && b.active());
    // Queue two slots while the worker cannot take the mutex, replacing a
    // pending request on slot 4. A bad ID must signal fallback, never EOF.
    const auto savedDir = fs::current_path();
    fs::current_path(fs::absolute(argv[1]).parent_path());
    VoiceBank bank;
    std::unique_lock<std::mutex> lock(ambienceMutex);
    assert(bank.enqueue(0, 11, 4, 7, "V451001.AFS", 0.5f, 32));
    assert(bank.enqueue(2, 12, 3, 100, "V450001.AFS", 1, 0));
    assert(bank.enqueue(2, 13, 3, 2, "V450001.AFS", 1, 0));
    assert(bank.enqueue(1, 14, 3, 65535, "V450001.AFS", 1, 0));
    assert(bank.slots[0].active() && bank.slots[2].active());
    for (int i = 0; i < 5000 && bank.started + bank.failed < 3; ++i)
    {
        lock.unlock();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        lock.lock();
    }
    assert(bank.started == 2 && bank.failed == 1 && bank.slots[1].gain.failed);
    assert(bank.slots[2].handle == 13 && bank.slots[2].pcm == b.pcm);
    assert(bank.slots[0].gain.envelope == 0);
    bank.slots[0].mix(music.data(), 32);
    assert(bank.slots[0].gain.envelope == 1);
    auto &gain = bank.slots[0].gain;
    gain.setVolume(0.25f, 32);
    bank.slots[0].mix(music.data(), 16);
    assert(gain.volume == 0.375f);
    bank.slots[0].mix(music.data(), 16);
    assert(gain.volume == 0.25f);
    while (!bank.slots[2].pcm.empty()) bank.slots[2].mix(music.data(), 1024);
    assert(bank.slots[2].active());
    bank.slots[2].mix(music.data(), 1024);
    assert(!bank.slots[2].active() && bank.slots[0].active());
    bank.quitting = true;
    bank.wake.notify_one();
    lock.unlock();
    bank.worker.join();
    fs::current_path(savedDir);
    std::cout << "PASS 210 lines, " << compared << " mono frames x2; two voices, 27.ADX backing, pause and stop fade\n";
}
