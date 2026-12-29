#include "guest_epoch.h"

#include <cstdio>
#include <cstdlib>
#include <thread>

using Gate = r1_handover::GuestEpoch;
#define CHECK(expr) do { if (!(expr)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); std::abort(); \
} } while (false)

struct Event {
    HANDLE h = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    Event() { CHECK(h); }
    ~Event() { CloseHandle(h); }
    void signal() { CHECK(SetEvent(h)); }
    void wait() { CHECK(WaitForSingleObject(h, 5000) == WAIT_OBJECT_0); }
};

static void stop_and_drain() {
    Gate gate;
    auto epoch = gate.begin();
    CHECK(epoch && !gate.begin());
    CHECK(gate.drain(epoch, 0).result == Gate::Result::failed);
    Event ready, stopped, release;
    auto ticket = gate.reserve(epoch, Gate::Kind::spurs, 0x1110);
    CHECK(ticket);
    std::thread worker([&] {
        CHECK(gate.bind_current(ticket));
        CHECK(gate.checkpoint(ticket, 0x2220));
        ready.signal();
        CHECK(WaitForSingleObject(gate.stop_event(), 5000) == WAIT_OBJECT_0);
        CHECK(!gate.checkpoint(ticket, 0x3330));
        stopped.signal();
        release.wait(); // stop observed, but host epilogue still owns guest data
    });
    ready.wait();
    CHECK(!gate.cancel_unstarted(ticket));
    CHECK(gate.request_stop(epoch));
    CHECK(!gate.reserve(epoch, Gate::Kind::ppu, 0));
    stopped.wait();
    const auto start = GetTickCount64();
    auto report = gate.drain(epoch, 30);
    CHECK(GetTickCount64() - start < 2000);
    CHECK(report.result == Gate::Result::timeout && report.count == 1);
    CHECK(report.live[0].kind == Gate::Kind::spurs && report.live[0].pc == 0x3330);
    CHECK(report.live[0].tid && report.live[0].ticket.id == ticket.id);
    CHECK(!gate.begin());
    release.signal();
    CHECK(gate.drain(epoch, 2000).result == Gate::Result::drained);
    worker.join();

    auto next = gate.begin();
    CHECK(next && next != epoch);
    CHECK(WaitForSingleObject(gate.stop_event(), 0) == WAIT_TIMEOUT);
    CHECK(!gate.request_stop(epoch) && !gate.reserve(epoch, Gate::Kind::spu, 0));
    CHECK(!gate.bind_current(ticket));
    CHECK(gate.request_stop(next));
    CHECK(gate.drain(next, 0).result == Gate::Result::drained);
}

static void delayed_start() {
    Gate gate;
    auto epoch = gate.begin();
    auto ticket = gate.reserve(epoch, Gate::Kind::raw_spu, 0x400);
    auto failed = gate.reserve(epoch, Gate::Kind::ppu, 0x1000);
    CHECK(ticket && failed && gate.request_stop(epoch));
    CHECK(gate.cancel_unstarted(failed) && !gate.cancel_unstarted(failed));
    auto report = gate.drain(epoch, 0);
    CHECK(report.result == Gate::Result::timeout && report.count == 1);
    CHECK(!report.live[0].tid && report.live[0].pc == 0x400 && !gate.begin());
    Event bound, release;
    std::thread worker([&] {
        CHECK(!gate.bind_current(ticket));
        bound.signal();
        release.wait();
    });
    bound.wait();
    report = gate.drain(epoch, 0);
    CHECK(report.result == Gate::Result::timeout && report.live[0].tid);
    CHECK(!gate.begin());
    release.signal();
    CHECK(gate.drain(epoch, 2000).result == Gate::Result::drained);
    worker.join();
}

static void concurrent_workers() {
    Gate gate;
    auto epoch = gate.begin();
    std::array<Gate::Ticket, Gate::capacity> tickets{};
    for (auto& t : tickets) {
        t = gate.reserve(epoch, Gate::Kind::spu, 0x88);
        CHECK(t);
    }
    CHECK(!gate.reserve(epoch, Gate::Kind::ppu, 0));
    Event ready[2];
    std::thread workers[2];
    for (unsigned i = 0; i < 2; ++i) {
        workers[i] = std::thread([&, i] {
            CHECK(gate.bind_current(tickets[i]));
            ready[i].signal();
            CHECK(WaitForSingleObject(gate.stop_event(), 5000) == WAIT_OBJECT_0);
        });
        ready[i].wait();
    }
    for (unsigned i = 2; i < tickets.size(); ++i) CHECK(gate.cancel_unstarted(tickets[i]));
    CHECK(gate.request_stop(epoch));
    CHECK(gate.drain(epoch, INFINITE).result == Gate::Result::failed);
    CHECK(!gate.begin());
    CHECK(gate.drain(epoch, 2000).result == Gate::Result::drained);
    for (auto& w : workers) w.join();
}

int main() {
    stop_and_drain();
    delayed_start();
    concurrent_workers();
    std::puts("guest epoch tests passed");
}
