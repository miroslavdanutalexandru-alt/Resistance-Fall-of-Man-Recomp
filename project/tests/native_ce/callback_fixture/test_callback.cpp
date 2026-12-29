#include "callback_fence.h"
#include "../handoff_fixture/guest_epoch.h"
#include <cstdio>
#include <cstdlib>
#include <thread>

extern "C" BOOL test_dispatch(callback_fence*, uint64_t, callback_source, uint32_t,
                              void (*)(void*), void*);

#define CHECK(expr) do { if (!(expr)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); std::abort(); \
} } while (false)

struct Event {
    HANDLE h = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    void signal() { CHECK(SetEvent(h)); }
    void wait() { CHECK(WaitForSingleObject(h, 3000) == WAIT_OBJECT_0); }
    ~Event() { CloseHandle(h); }
};

static void lifecycle()
{
    callback_fence f{};
    callback_report report{};
    CHECK(!callback_begin(&f, 0));
    CHECK(!callback_enter(&f, 1, CB_TIMER, 0).serial);
    CHECK(callback_begin(&f, 1));
    CHECK(!callback_close(&f, 2));
    CHECK(callback_drain(&f, 1, 0, &report) == CB_INVALID);
    auto old = callback_enter(&f, 1, CB_AUDIO, 0);
    CHECK(callback_leave(&f, old));
    callback_ticket tickets[CB_CAPACITY];
    for (auto& t : tickets) {
        t = callback_enter(&f, 1, CB_SYSUTIL, 42);
        CHECK(t.serial);
    }
    CHECK(!callback_enter(&f, 1, CB_AUDIO, 0).serial);
    CHECK(!callback_leave(&f, old));
    std::thread foreign([&] { CHECK(!callback_leave(&f, tickets[0])); });
    foreign.join();
    CHECK(callback_close(&f, 1));
    CHECK(callback_drain(&f, 1, INFINITE, &report) == CB_INVALID);
    CHECK(callback_drain(&f, 2, 0, &report) == CB_INVALID);
    CHECK(callback_drain(&f, 1, 0, &report) == CB_TIMEOUT && report.count == CB_CAPACITY);
    for (auto t : tickets) CHECK(callback_leave(&f, t));
    CHECK(!callback_begin(&f, 2));
    CHECK(callback_drain(&f, 1, 0, &report) == CB_DRAINED);
    CHECK(!callback_begin(&f, 1));
}

struct Block {
    Event entered, release, resume;
    int writes = 0;
    static void body(void* context) {
        auto& b = *static_cast<Block*>(context);
        b.entered.signal();
        b.release.wait();
        ++b.writes;
    }
};

static void persistent_workers()
{
    using r1_handover::GuestEpoch;
    GuestEpoch guest;
    callback_fence f{};
    callback_report report{};
    Block blocks[CB_SOURCE_COUNT];
    std::thread workers[CB_SOURCE_COUNT];
    const auto first = guest.begin();
    CHECK(callback_begin(&f, first));
    uint64_t next = 0;
    for (unsigned i = 0; i < CB_SOURCE_COUNT; ++i) {
        workers[i] = std::thread([&, i] {
            auto source = static_cast<callback_source>(i);
            auto& b = blocks[i];
            CHECK(test_dispatch(&f, first, source, 100 + i, Block::body, &b));
            b.resume.wait();
            CHECK(!test_dispatch(&f, first, source, 100 + i, Block::body, &b));
            CHECK(test_dispatch(&f, next, source, 100 + i, Block::body, &b));
        });
    }
    for (auto& b : blocks) b.entered.wait();
    CHECK(callback_close(&f, first));
    CHECK(guest.request_stop(first));
    CHECK(guest.drain(first, 100).result == GuestEpoch::Result::drained);
    CHECK(callback_drain(&f, first, 5, &report) == CB_TIMEOUT);
    CHECK(report.count == CB_SOURCE_COUNT && !callback_begin(&f, first + 1));
    unsigned mask = 0;
    for (unsigned i = 0; i < report.count; ++i) {
        const auto& w = report.live[i];
        CHECK(w.tid && w.tag == 100u + w.source);
        mask |= 1u << w.source;
        CHECK(!callback_enter(&f, first, w.source, w.tag).serial);
    }
    CHECK(mask == (1u << CB_SOURCE_COUNT) - 1);
    for (auto& b : blocks) b.release.signal();
    CHECK(callback_drain(&f, first, 3000, &report) == CB_DRAINED && !report.count);
    for (auto& b : blocks) CHECK(b.writes == 1);
    next = guest.begin();
    CHECK(callback_begin(&f, next));
    for (auto& b : blocks) b.resume.signal();
    for (auto& w : workers) w.join();
    for (auto& b : blocks) CHECK(b.writes == 2);
    CHECK(callback_close(&f, next) && guest.request_stop(next));
    CHECK(callback_drain(&f, next, 100, &report) == CB_DRAINED);
    CHECK(guest.drain(next, 100).result == GuestEpoch::Result::drained);
}

int main()
{
    lifecycle();
    persistent_workers();
}
