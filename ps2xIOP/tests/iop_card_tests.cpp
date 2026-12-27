#include "emulator/core/sio2.h"

#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>

using ps2x::iop::detail::MemoryCard;
namespace fs = std::filesystem;

int main()
{
    // Use a private directory so a parallel test or a real save cannot be overwritten.
    const fs::path dir = "test-card-" + std::to_string(std::random_device{}());
    if (!fs::create_directory(dir))
        return 1;
    const fs::path path = dir / "slot.ps2";
    struct Cleanup
    {
        fs::path path;
        ~Cleanup()
        {
            std::error_code ec;
            fs::remove(path, ec);
            fs::remove(path.parent_path(), ec);
        }
    } cleanup{path};

    const std::array<uint8_t, 4> marker{0x5a, 0xa5, 0xc3, 0x3c};
    MemoryCard card;
    card.insert(path.string());
    card.write(marker.data(), marker.size());
    card.setAddress(MemoryCard::PageCount - 1);
    card.write(marker.data(), marker.size());
    card.eject();
    if (fs::file_size(path) != MemoryCard::ImageSize)
        return 1;

    MemoryCard reload;
    reload.insert(path.string());
    std::array<uint8_t, 4> bytes{};
    for (uint32_t page : {0u, MemoryCard::PageCount - 1})
    {
        reload.setAddress(page);
        reload.read(bytes.data(), bytes.size());
        if (bytes != marker)
        {
            std::cerr << "Card did not retain page " << page << '\n';
            return 1;
        }
    }

    // Out-of-range page numbers must never alias the card header.
    reload.setAddress(0x10000000u);
    reload.eraseBlock();
    reload.eject();
    reload.insert(path.string());
    reload.read(bytes.data(), bytes.size());
    if (bytes != marker)
    {
        std::cerr << "Invalid erase damaged page zero after remount\n";
        return 1;
    }
    reload.setAddress(MemoryCard::PageCount - 1);
    std::array<uint8_t, MemoryCard::RawPageSize + 1> last{};
    reload.read(last.data(), last.size());
    if (last.front() != marker.front() || last.back() != 0xff || reload.address() != MemoryCard::ImageSize)
        return 1;
    reload.setAddress(MemoryCard::PageCount);
    reload.write(marker.data(), marker.size());
    reload.read(bytes.data(), bytes.size());
    for (auto b : bytes)
        if (b != 0xff)
            return 1;

    // A pre-created empty file must behave like an absent card image.
    reload.eject();
    if (!std::ofstream(path, std::ios::binary | std::ios::trunc))
        return 1;
    reload.insert(path.string());
    reload.setAddress(2);
    reload.write(marker.data(), marker.size());
    reload.eject();
    reload.insert(path.string());
    reload.read(bytes.data(), bytes.size());
    if (bytes != std::array<uint8_t, 4>{0xff, 0xff, 0xff, 0xff} || fs::file_size(path) != MemoryCard::ImageSize)
    {
        std::cerr << "First write to an empty file did not preserve erased pages after remount\n";
        return 1;
    }
    reload.setAddress(2);
    reload.read(bytes.data(), bytes.size());
    if (bytes != marker)
        return 1;

    // Never let a short, nonempty image be patched as though it were a raw card.
    reload.eject();
    std::ofstream(path, std::ios::binary | std::ios::trunc).put('X');
    reload.insert(path.string());
    const bool mounted = reload.present();
    reload.setAddress(2);
    reload.write(marker.data(), marker.size());
    reload.eraseBlock();
    reload.eject();
    if (mounted || fs::file_size(path) != 1 || std::ifstream(path, std::ios::binary).get() != 'X')
    {
        std::cerr << "Truncated card was mounted or modified\n";
        return 1;
    }
    return 0;
}
