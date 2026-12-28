#include <cstdio>
#include <cstdlib>

#include "fake_store.hpp"

using esp_bootloader::TransferSession;
using Bytes = std::vector<uint8_t>;

#define CHECK(condition)                                                          \
    do {                                                                          \
        if (!(condition)) {                                                       \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);  \
            std::exit(1);                                                         \
        }                                                                         \
    } while (0)

namespace {

constexpr uint32_t kWindow = 64;

struct Fixture {
    FakeStore store;
    std::vector<Bytes> sent;
    TransferSession session{store, kWindow, [this](const uint8_t *d, size_t n) { sent.emplace_back(d, d + n); }};

    void control(const Bytes &message) { session.onControl(message.data(), message.size()); }
    void data(uint32_t offset, const Bytes &payload)
    {
        Bytes message = le32(offset);
        message.insert(message.end(), payload.begin(), payload.end());
        session.onData(message.data(), message.size());
    }
    void begin(uint8_t slot, uint32_t size)
    {
        Bytes message = {TransferSession::kBegin, slot};
        const Bytes encoded = le32(size);
        message.insert(message.end(), encoded.begin(), encoded.end());
        control(message);
    }
    Bytes last() const { return sent.empty() ? Bytes{} : sent.back(); }

    static Bytes le32(uint32_t v)
    {
        return {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)};
    }
    static Bytes event(uint8_t type, uint32_t value)
    {
        Bytes message = {type};
        const Bytes encoded = le32(value);
        message.insert(message.end(), encoded.begin(), encoded.end());
        return message;
    }
    static Bytes done(uint8_t command) { return {TransferSession::kDone, command}; }
    static Bytes error(uint8_t command, uint32_t code)
    {
        Bytes message = {TransferSession::kError, command};
        const Bytes encoded = le32(code);
        message.insert(message.end(), encoded.begin(), encoded.end());
        return message;
    }
};

Bytes pattern(size_t size, size_t start = 0)
{
    Bytes bytes(size);
    for (size_t i = 0; i < size; i++) bytes[i] = uint8_t((start + i) * 7);
    return bytes;
}

void installsAnImage()
{
    Fixture f;
    f.begin(1, 40);
    CHECK(f.last() == Fixture::event(TransferSession::kReady, kWindow));
    f.data(0, pattern(10));
    CHECK(f.sent.size() == 1);  // less than a quarter window: nothing to acknowledge yet
    f.data(10, pattern(10, 10));
    CHECK(f.last() == Fixture::event(TransferSession::kAck, 20));
    f.data(20, pattern(20, 20));
    CHECK(f.last() == Fixture::event(TransferSession::kAck, 40));
    f.control({TransferSession::kFinish});
    CHECK(f.last() == Fixture::done(TransferSession::kFinish));
    CHECK(f.store.slots[1].installed);
    CHECK(f.store.slots[1].data == pattern(40));
    CHECK(f.store.aborts == 0);
}

void recoversFromLostAndRepeatedPackets()
{
    Fixture f;
    f.begin(1, 40);
    f.data(0, pattern(10));
    f.data(20, pattern(10, 20));
    CHECK(f.last() == Fixture::event(TransferSession::kGap, 10));
    const size_t count = f.sent.size();
    f.data(30, pattern(10, 30));
    CHECK(f.sent.size() == count);  // one report per gap
    f.data(0, pattern(10));
    CHECK(f.last() == Fixture::event(TransferSession::kAck, 10));  // repeated
    f.data(5, pattern(20, 5));  // overlaps what is already there
    f.data(35, pattern(5, 35));
    CHECK(f.last() == Fixture::event(TransferSession::kGap, 25));  // a second gap is reported again
    f.data(25, pattern(15, 25));
    f.control({TransferSession::kFinish});
    CHECK(f.last() == Fixture::done(TransferSession::kFinish));
    CHECK(f.store.slots[1].data == pattern(40));
}

void refusesBadInstalls()
{
    Fixture f;
    f.begin(9, 40);
    CHECK(f.last() == Fixture::error(TransferSession::kBegin, FakeStore::kNotFound));
    f.begin(0, 40);
    CHECK(f.last() == Fixture::error(TransferSession::kBegin, TransferSession::kInvalidState));
    f.begin(1, FakeStore::kCapacity + 1);
    CHECK(f.last() == Fixture::error(TransferSession::kBegin, TransferSession::kInvalidSize));

    f.begin(1, 40);
    f.data(0, pattern(10));
    f.control({TransferSession::kFinish});
    CHECK(f.last() == Fixture::error(TransferSession::kFinish, TransferSession::kInvalidSize));
    f.data(10, pattern(31, 10));  // one byte more than announced
    CHECK(f.last() == Fixture::error(TransferSession::kBegin, TransferSession::kInvalidSize));
    CHECK(f.store.aborts == 1);
    f.control({TransferSession::kFinish});
    CHECK(f.last() == Fixture::error(TransferSession::kFinish, TransferSession::kInvalidState));
}

void reportsFlashAndImageErrors()
{
    Fixture f;
    f.begin(1, 40);
    f.store.writeError = 0x107;
    f.data(0, pattern(10));
    CHECK(f.last() == Fixture::error(TransferSession::kBegin, 0x107));
    CHECK(f.store.aborts == 1);

    f.store.writeError = 0;
    f.store.finishError = 0x1503;
    f.begin(1, 10);
    f.data(0, pattern(10));
    f.control({TransferSession::kFinish});
    CHECK(f.last() == Fixture::error(TransferSession::kFinish, 0x1503));
    CHECK(!f.store.slots[1].installed);
    CHECK(f.store.aborts == 1);  // finish() already ended it
}

void dropsTheInstallWhenTheClientLeaves()
{
    Fixture f;
    f.begin(1, 40);
    f.data(0, pattern(10));
    f.session.reset();
    CHECK(f.store.aborts == 1);
    const size_t count = f.sent.size();
    f.data(10, pattern(10, 10));
    CHECK(f.sent.size() == count);
    f.session.reset();
    CHECK(f.store.aborts == 1);
    f.begin(2, 40);
    CHECK(f.last() == Fixture::event(TransferSession::kReady, kWindow));
}

void handlesOtherCommands()
{
    Fixture f;
    f.control({TransferSession::kList});
    CHECK(f.sent.size() == 4);
    const Bytes first = {TransferSession::kApp, 0, 3, 0, 0, 4, 0, 4, 'a', 'p', 'p', '0', 3, '1', '.', '0'};
    CHECK(f.sent[0] == first);
    const Bytes second = {TransferSession::kApp, 1, 0, 0, 0, 4, 0, 0, 0};
    CHECK(f.sent[1] == second);
    CHECK(f.last() == Fixture::done(TransferSession::kList));

    f.control({TransferSession::kLaunch, 1});
    CHECK(f.last() == Fixture::error(TransferSession::kLaunch, FakeStore::kNotFound));
    CHECK(!f.session.launchRequested());
    f.begin(1, 40);
    f.control({TransferSession::kLaunch, 0});
    CHECK(f.last() == Fixture::error(TransferSession::kLaunch, TransferSession::kInvalidState));
    f.control({TransferSession::kAbort});
    CHECK(f.last() == Fixture::done(TransferSession::kAbort));
    f.control({TransferSession::kLaunch, 0});
    CHECK(f.last() == Fixture::done(TransferSession::kLaunch));
    CHECK(f.session.launchRequested());
    CHECK(f.store.selected == 0);

    f.control({TransferSession::kRemove, 0});
    CHECK(f.last() == Fixture::done(TransferSession::kRemove));
    f.control({TransferSession::kRemove});
    CHECK(f.last() == Fixture::error(TransferSession::kRemove, TransferSession::kInvalidArg));
    f.control({0x7f});
    CHECK(f.last() == Fixture::error(0x7f, TransferSession::kInvalidArg));
    f.control({});
    f.session.onData(nullptr, 0);
}

}  // namespace

int main()
{
    installsAnImage();
    recoversFromLostAndRepeatedPackets();
    refusesBadInstalls();
    reportsFlashAndImageErrors();
    dropsTheInstallWhenTheClientLeaves();
    handlesOtherCommands();
    std::puts("ok");
}
