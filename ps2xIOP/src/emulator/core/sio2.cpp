#include "sio2.h"

#include <atomic>
#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <thread>

#if defined(__vita__)
#include <psp2/kernel/threadmgr.h>
#endif

std::atomic<unsigned> g_ps2CardWrites{0u}; // how often the game has written to a memory card (story bot)
void (*g_ps2CardWritten)(const char *path) = nullptr; // called after a card file was written (the save data of the Vita follows it)

namespace ps2x::iop::detail
{
    namespace
    {
        constexpr uint8_t kModePad = 0x01u;
        constexpr uint8_t kModeMultitap = 0x21u;
        constexpr uint8_t kModeMemcard = 0x81u;
        constexpr uint32_t kCtrlStart = 0x1u;

        // Writes the pages of the cards to their files, on a thread of its own. The game writes a save page by page, some thousand
        // of them, and each used to go to the Vita's memory card at once: the picture stood still for 13 seconds per save (first
        // logs of the story bot on the console). Now the pages of a moment go out together, neighbours in one piece. A page is on
        // the way for half a second at most.
        class PageWriter
        {
        public:
            static constexpr uint32_t kPage = 528u;
            static PageWriter &get()
            {
                static PageWriter *writer = new PageWriter; // never destroyed: the thread may still write while the program ends
                return *writer;
            }
            void put(const std::string &path, const std::vector<uint8_t> &image, uint32_t offset, size_t size)
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                if (!m_started)
                {
                    m_started = true;
                    std::thread([this] { run(); }).detach();
                    std::atexit([] { get().flush(); });
                }
                Pages &pages = m_waiting[path];
                for (uint32_t page = offset / kPage; page * kPage < offset + size; ++page)
                {
                    std::array<uint8_t, kPage> &copy = pages[page];
                    const size_t from = size_t{page} * kPage, count = std::min<size_t>(kPage, image.size() - from);
                    std::memcpy(copy.data(), image.data() + from, count);
                }
                m_wake.notify_all();
            }
            // Comes back when everything is in the files.
            void flush()
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_hurry = true;
                m_wake.notify_all();
                m_done.wait_for(lock, std::chrono::seconds(20), [this] { return m_waiting.empty() && !m_busy; });
                m_hurry = false;
            }

        private:
            using Pages = std::map<uint32_t, std::array<uint8_t, kPage>>;
            void run()
            {
#if defined(__vita__)
                sceKernelChangeThreadPriority(sceKernelGetThreadId(), 170);
                sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), 0x10000); // core 0: not the game's
#endif
                std::unique_lock<std::mutex> lock(m_mutex);
                for (;;)
                {
                    m_wake.wait(lock, [this] { return !m_waiting.empty(); });
                    m_wake.wait_for(lock, std::chrono::milliseconds(400), [this] { return m_hurry; }); // more will come
                    std::map<std::string, Pages> now;
                    now.swap(m_waiting);
                    m_busy = true;
                    lock.unlock();
                    for (const auto &[path, pages] : now)
                        write(path, pages);
                    lock.lock();
                    m_busy = false;
                    m_done.notify_all();
                }
            }
            static void write(const std::string &path, const Pages &pages)
            {
                std::FILE *file = std::fopen(path.c_str(), "r+b");
                if (!file)
                {
                    std::cerr << "[SIO2] cannot open the memory card " << path << " for writing" << std::endl;
                    return;
                }
                bool good = true;
                std::vector<uint8_t> piece;
                for (auto page = pages.begin(); page != pages.end();)
                {
                    const uint32_t first = page->first;
                    piece.clear();
                    for (uint32_t next = first; page != pages.end() && page->first == next; ++page, ++next)
                    {
                        const size_t left = MemoryCard::ImageSize - size_t{next} * kPage;
                        piece.insert(piece.end(), page->second.begin(), page->second.begin() + static_cast<std::ptrdiff_t>(std::min<size_t>(kPage, left)));
                    }
                    good = std::fseek(file, static_cast<long>(first * kPage), SEEK_SET) == 0 && std::fwrite(piece.data(), 1u, piece.size(), file) == piece.size() && good;
                }
                good = std::fclose(file) == 0 && good;
                if (!good)
                    std::cerr << "[SIO2] memory card " << path << " could not be written" << std::endl;
                else if (g_ps2CardWritten)
                    g_ps2CardWritten(path.c_str());
            }

            std::mutex m_mutex;
            std::condition_variable m_wake, m_done;
            std::map<std::string, Pages> m_waiting;
            bool m_started = false, m_busy = false, m_hurry = false;
        };
    }

    // ---------------------------------------------------------------------------------------------------------------
    // MemoryCard

    void MemoryCard::insert(std::string path)
    {
        PageWriter::get().flush();
        m_path = std::move(path);
        m_present = true;
        m_loaded = false;
        m_fileExists = false;
        m_image.clear();
        m_address = 0;
        terminator = 0x55u;
        if (m_path.empty())
            return;

        // Probe before advertising the card, without allocating its 8 MiB image.
        // An absent file or empty placeholder can be initialized on first write.
        // Never format a truncated file or one we could not inspect.
        if (std::FILE *file = std::fopen(m_path.c_str(), "rb"))
        {
            const long length = std::fseek(file, 0, SEEK_END) == 0 ? std::ftell(file) : -1L;
            std::fclose(file);
            m_present = length == 0 || length >= static_cast<long>(ImageSize);
        }
        else
            m_present = errno == ENOENT;
        if (!m_present)
            std::cerr << "[SIO2] refusing short or unreadable memory card " << m_path << std::endl;
    }

    void MemoryCard::eject()
    {
        PageWriter::get().flush();
        m_present = false;
        m_loaded = false;
        m_image.clear();
    }

    void MemoryCard::load()
    {
        if (m_loaded)
            return;
        m_loaded = true;
        m_image.assign(ImageSize, 0xFFu); // unformatted
        if (!m_present || m_path.empty())
            return;
        std::ifstream file(m_path, std::ios::binary);
        if (!file)
        {
            if (errno != ENOENT)
                m_present = false;
            return;
        }
        file.read(reinterpret_cast<char *>(m_image.data()), static_cast<std::streamsize>(m_image.size()));
        // An empty placeholder needs the full erased image on first write. Seeking
        // straight to the target page would leave zeroes in the preceding pages.
        m_fileExists = file.gcount() == static_cast<std::streamsize>(m_image.size());
        if (file.bad() || (!m_fileExists && (!file.eof() || file.gcount() != 0)))
        {
            m_present = false;
            std::cerr << "[SIO2] memory card read failed or image shortened " << m_path << std::endl;
        }
    }

    const std::vector<uint8_t> &MemoryCard::image()
    {
        load();
        return m_image;
    }

    void MemoryCard::persist(uint32_t offset, size_t size)
    {
        if (m_path.empty() || size == 0u)
            return;
        if (!m_fileExists)
        {
            // First write: the file is created with the whole image
            std::ofstream file(m_path, std::ios::binary | std::ios::trunc);
            if (!file)
            {
                std::cerr << "[SIO2] cannot create the memory card " << m_path << std::endl;
                return;
            }
            file.write(reinterpret_cast<const char *>(m_image.data()), static_cast<std::streamsize>(m_image.size()));
            file.close();
            m_fileExists = static_cast<bool>(file);
            if (m_fileExists && g_ps2CardWritten)
                g_ps2CardWritten(m_path.c_str());
            std::cerr << "[SIO2] memory card created at " << m_path << std::endl;
            return;
        }
        PageWriter::get().put(m_path, m_image, offset, size);
        g_ps2CardWrites.fetch_add(1u, std::memory_order_relaxed);
    }

    void MemoryCard::read(uint8_t *destination, size_t size)
    {
        load();
        const size_t count = std::min<size_t>(size, ImageSize - m_address);
        if (count)
            std::copy_n(m_image.data() + m_address, count, destination);
        if (size > count)
            std::fill_n(destination + count, size - count, uint8_t{0xFFu});
        m_address += static_cast<uint32_t>(count);
    }

    void MemoryCard::write(const uint8_t *source, size_t size)
    {
        load();
        const uint32_t start = m_address;
        if (!m_present || start >= ImageSize)
            return;
        const size_t count = std::min<size_t>(size, ImageSize - start);
        for (size_t i = 0; i < count; ++i)
            m_image[start + i] &= source[i];
        persist(start, count);
        m_address += static_cast<uint32_t>(count);
    }

    void MemoryCard::eraseBlock()
    {
        load();
        const uint32_t start = m_address;
        if (!m_present || start >= ImageSize)
            return;
        const size_t count = std::min<size_t>(RawPageSize * PagesPerBlock, ImageSize - start);
        std::fill_n(m_image.begin() + start, count, uint8_t{0xFFu});
        persist(start, count);
    }

    // ---------------------------------------------------------------------------------------------------------------
    // Sio2

    Sio2::Sio2()
    {
        const char *diag = std::getenv("PS2X_SIO2_DIAG");
        m_diag = diag != nullptr && diag[0] != '0';
        reset();
    }

    void Sio2::reset()
    {
        m_cmdQueue.fill(0u);
        m_portCtrl.fill(0u);
        m_ctrl = 0x3BCu;
        m_cmdStat = StatDisconnected;
        m_portStat = 0xFu;
        m_fifoStat = 0u;
        m_unknown78 = m_unknown7C = 0u;
        m_istat = 0u;
        m_out.clear();
        softReset();
        m_port = 0u;
        m_transferStarted = false;
        for (MemoryCard &card : m_cards)
            card.terminator = 0x55u;
    }

    void Sio2::softReset()
    {
        m_queueRead = false;
        m_queuePosition = 0u;
        m_commandLength = 0u;
        m_dmaBlockSize = 0u;
        m_queueComplete = false;
        m_in.clear();
        m_cmdStat = 0u;
    }

    void Sio2::setCardPathProvider(std::function<std::string(uint32_t port)> provider)
    {
        m_pathProvider = std::move(provider);
        m_cardPrepared.fill(false);
    }

    void Sio2::prepareCard(uint32_t port)
    {
        if (m_cardPrepared[port] || !m_pathProvider)
            return;
        m_cardPrepared[port] = true;
        const std::string path = m_pathProvider(port);
        if (path.empty())
            return;
        m_cards[port].insert(path);
        if (m_cards[port].present())
            std::cerr << "[SIO2] memory card in slot " << (port + 1u) << ": " << path << std::endl;
    }

    uint32_t Sio2::read32(uint32_t physical)
    {
        const uint32_t offset = physical - RegBase;
        if (offset < 0x40u)
            return m_cmdQueue[offset >> 2u];
        if (offset < 0x60u)
            return m_portCtrl[(offset - 0x40u) >> 2u];
        switch (physical)
        {
        case RegFifoOut:
            return readFifo();
        case RegCtrl:
            return m_ctrl;
        case RegRecv1:
            return m_cmdStat;
        case RegRecv2:
            return m_portStat;
        case RegRecv3:
            return m_fifoStat;
        case 0x1F808278u:
            return m_unknown78;
        case 0x1F80827Cu:
            return m_unknown7C;
        case RegIstat:
            return m_istat;
        default:
            return 0u;
        }
    }

    void Sio2::write32(uint32_t physical, uint32_t value)
    {
        const uint32_t offset = physical - RegBase;
        if (offset < 0x40u)
        {
            m_cmdQueue[offset >> 2u] = value;
            if (offset == 0u)
            {
                softReset(); // a new queue: whatever was left unread from the previous one is dropped
                m_out.clear();
            }
            return;
        }
        if (offset < 0x60u)
        {
            m_portCtrl[(offset - 0x40u) >> 2u] = value;
            return;
        }
        switch (physical)
        {
        case RegFifoIn:
            writeFifo(static_cast<uint8_t>(value));
            return;
        case RegCtrl:
            if ((value & kCtrlStart) != 0u)
            {
                // Commands were processed as their bytes arrived: the transfer finishes at once.
                m_istat |= 1u;
                m_transferStarted = true;
            }
            m_ctrl = value & ~kCtrlStart;
            return;
        case RegRecv1:
            m_cmdStat = value;
            return;
        case RegRecv2:
            m_portStat = value;
            return;
        case RegRecv3:
            m_fifoStat = value;
            return;
        case 0x1F808278u:
            m_unknown78 = value;
            return;
        case 0x1F80827Cu:
            m_unknown7C = value;
            return;
        case RegIstat:
            m_istat &= ~value;
            return;
        default:
            return;
        }
    }

    bool Sio2::takeTransferStarted() noexcept
    {
        const bool started = m_transferStarted;
        m_transferStarted = false;
        return started;
    }

    uint8_t Sio2::readFifo()
    {
        if (m_out.empty())
            return 0xFFu;
        const uint8_t value = m_out.front();
        m_out.pop_front();
        return value;
    }

    uint8_t Sio2::popIn()
    {
        if (m_in.empty())
            return 0u;
        const uint8_t value = m_in.front();
        m_in.pop_front();
        return value;
    }

    void Sio2::writeFifo(uint8_t value)
    {
        if (!m_queueRead)
        {
            if (m_queuePosition >= m_cmdQueue.size())
                return;
            const uint32_t command = m_cmdQueue[m_queuePosition];
            m_port = command & 1u;
            m_commandLength = (command >> 8u) & 0x3FFu;
            m_queueRead = true;
            m_queueComplete = m_commandLength == 0u;
            m_in.clear();
        }
        if (m_queueComplete)
            return;
        m_in.push_back(value);
        if ((m_dmaBlockSize == 0u && m_in.size() == m_commandLength) ||
            (m_dmaBlockSize != 0u && m_in.size() == m_dmaBlockSize))
        {
            m_queueRead = false;
            ++m_queuePosition;
            process();
        }
    }

    void Sio2::process()
    {
        const size_t outStart = m_out.size();
        const uint8_t mode = popIn();
        switch (mode)
        {
        case kModeMemcard:
            memcard();
            break;
        case kModePad:
        case kModeMultitap:
        default:
            absentDevice(false);
            break;
        }
        // The reply is as long as the command (and, with DMA, whole blocks)
        const size_t produced = m_out.size() - outStart;
        const size_t expected = m_dmaBlockSize != 0u ? ((produced + m_dmaBlockSize - 1u) / m_dmaBlockSize) * m_dmaBlockSize
                                                     : m_commandLength;
        for (size_t i = produced; i < expected; ++i)
            m_out.push_back(m_dmaBlockSize != 0u ? 0x00u : 0xFFu);
    }

    void Sio2::absentDevice(bool memcard)
    {
        // Nobody answers: all 0xFF and the port's "device missing" bit
        if (memcard)
            m_cmdStat = StatDisconnected;
        else
        {
            m_cmdStat |= (m_cmdStat & 0x100u) ? 0x200u : 0x100u;
            m_cmdStat |= m_port == 0u ? 0x1D000u : 0x2D000u;
        }
        m_out.push_back(0xFFu);
        while (!m_in.empty())
        {
            m_in.pop_front();
            m_out.push_back(0xFFu);
        }
    }

    void Sio2::memcard()
    {
        prepareCard(m_port);
        MemoryCard &card = m_cards[m_port];
        if (!card.present())
        {
            absentDevice(true);
            return;
        }
        m_cmdStat = StatConnected;
        const uint8_t command = popIn();
        m_lastCardCommand = command;
        if (m_diag)
            std::cerr << "[SIO2] mc" << m_port << " cmd=0x" << std::hex << static_cast<int>(command) << std::dec
                      << " len=" << m_commandLength << std::endl;

        // The first two positions are 0x81 and the command. Padding is counted from here.
        const size_t base = m_out.size();
        m_out.push_back(0x00u);
        m_out.push_back(0x00u);
        auto terminator = [&](size_t length)
        {
            while (m_out.size() - base + 2u < length)
                m_out.push_back(0x00u);
            m_out.push_back(0x2Bu);
            m_out.push_back(card.terminator);
        };

        switch (command)
        {
        case 0x11u: // probe
        case 0x12u: // end of write/erase
        case 0x81u: // end of read/write
            terminator(4u);
            break;
        case 0x21u: // set the erase, write or read page
        case 0x22u:
        case 0x23u:
        {
            uint32_t page = 0u;
            for (uint32_t i = 0; i < 4u; ++i)
                page |= static_cast<uint32_t>(popIn()) << (i * 8u);
            (void)popIn(); // XOR de los 4 bytes
            card.setAddress(page);
            terminator(9u);
            break;
        }
        case 0x26u: // specs: 512 bytes per page, 16 pages per block, 0x4000 pages
        {
            const uint8_t specs[8] = {0x00u, 0x02u, 0x10u, 0x00u, 0x00u, 0x40u, 0x00u, 0x00u};
            uint8_t checksum = 0u;
            m_out.push_back(0x2Bu);
            for (uint8_t value : specs)
            {
                checksum ^= value;
                m_out.push_back(value);
            }
            m_out.push_back(checksum);
            m_out.push_back(card.terminator);
            break;
        }
        case 0x27u: // set terminator
            card.terminator = popIn();
            m_out.push_back(0x00u);
            m_out.push_back(0x2Bu);
            m_out.push_back(card.terminator);
            break;
        case 0x28u: // read terminator
            m_out.push_back(0x2Bu);
            m_out.push_back(card.terminator);
            m_out.push_back(card.terminator);
            break;
        case 0x42u: // write data to the current page
        {
            const uint8_t length = popIn();
            m_out.push_back(0x00u);
            m_out.push_back(0x2Bu);
            std::vector<uint8_t> data(length);
            uint8_t checksum = 0u;
            for (uint8_t &value : data)
            {
                value = popIn();
                checksum ^= value;
                m_out.push_back(0x00u);
            }
            card.write(data.data(), data.size());
            m_out.push_back(checksum);
            m_out.push_back(card.terminator);
            break;
        }
        case 0x43u: // read data from the current page
        {
            const uint8_t length = popIn();
            m_out.push_back(0x00u);
            m_out.push_back(0x2Bu);
            std::vector<uint8_t> data(length);
            card.read(data.data(), data.size());
            uint8_t checksum = 0u;
            for (uint8_t value : data)
            {
                checksum ^= value;
                m_out.push_back(value);
            }
            m_out.push_back(checksum);
            m_out.push_back(card.terminator);
            break;
        }
        case 0x82u: // erase the block (16 pages) of the set page
            card.eraseBlock();
            terminator(4u);
            break;
        case 0xBFu:
        case 0xF7u:
            terminator(5u);
            break;
        case 0xF3u: // reset authentication
            card.terminator = 0x55u;
            terminator(5u);
            break;
        case 0xF0u: // MagicGate authentication: accepted without encryption (secrman is HLE)
        {
            const uint8_t step = popIn();
            switch (step)
            {
            case 0x01u:
            case 0x02u:
            case 0x04u:
            case 0x0Fu:
            case 0x11u:
            case 0x13u:
            {
                m_out.push_back(0x00u);
                m_out.push_back(0x2Bu);
                uint8_t checksum = 0u;
                for (int i = 0; i < 8; ++i)
                {
                    checksum ^= popIn();
                    m_out.push_back(0x00u);
                }
                m_out.push_back(checksum);
                m_out.push_back(card.terminator);
                break;
            }
            case 0x06u:
            case 0x07u:
            case 0x0Bu:
                terminator(14u);
                break;
            default:
                terminator(5u);
                break;
            }
            break;
        }
        default:
            std::cerr << "[SIO2] comando de memory card no emulado 0x" << std::hex << static_cast<int>(command)
                      << std::dec << std::endl;
            break;
        }
        m_in.clear();
    }

    void Sio2::dmaIn(const uint8_t *source, size_t blockBytes, size_t blocks)
    {
        m_dmaBlockSize = blockBytes;
        for (size_t i = 0; i < blockBytes * blocks; ++i)
            writeFifo(source[i]);
    }

    void Sio2::dmaOut(uint8_t *destination, size_t bytes)
    {
        for (size_t i = 0; i < bytes; ++i)
            destination[i] = readFifo();
    }
}

// Before the program ends without its usual way out.
void ps2FlushMemoryCards()
{
    ps2x::iop::detail::PageWriter::get().flush();
}
