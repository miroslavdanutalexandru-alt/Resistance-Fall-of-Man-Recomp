#pragma once

#include <windows.h>
#include <array>
#include <cstdint>

namespace r1_handover {

// One host-owned gate per guest domain. Keep it and the VM alive on timeout.
// Reserve BEFORE spawning; bind on the new thread before any guest access.
// Persistent host threads must not bind: they need a separate callback fence.
class GuestEpoch {
public:
    enum class Kind { ppu, spu, raw_spu, spurs, callback, service };
    struct Ticket {
        uint64_t epoch = 0, id = 0;
        explicit operator bool() const noexcept { return id != 0; }
    };
    struct Worker {
        Ticket ticket;
        Kind kind = Kind::ppu;
        uint32_t pc = 0;
        DWORD tid = 0; // zero: admitted, not yet bound
    };
    static constexpr unsigned capacity = 256;
    enum class Result { drained, timeout, failed };
    struct Report {
        Result result = Result::failed;
        DWORD error = 0;
        unsigned count = 0;
        std::array<Worker, capacity> live{};
    };

    GuestEpoch() noexcept : stop_(CreateEventW(nullptr, TRUE, TRUE, nullptr)) {}
    GuestEpoch(const GuestEpoch&) = delete;
    GuestEpoch& operator=(const GuestEpoch&) = delete;
    ~GuestEpoch() {
        for (auto& s : slots_) if (s.thread) CloseHandle(s.thread);
        if (stop_) CloseHandle(stop_);
    }

    // Single controller: begin -> request_stop -> drain -> reset -> begin.
    // Only reset the guest after a successful drain, while admission is closed.
    uint64_t begin() noexcept {
        Guard guard(lock_);
        if (!stop_ || !drained_ || error_ || epoch_ == UINT64_MAX || !ResetEvent(stop_))
            return 0;
        drained_ = false;
        accepting_ = true;
        return ++epoch_;
    }

    Ticket reserve(uint64_t epoch, Kind kind, uint32_t pc) noexcept {
        Guard guard(lock_);
        if (!accepting_ || epoch != epoch_ || next_ == UINT64_MAX) return {};
        for (auto& s : slots_) {
            if (s.worker.ticket && !reap(s)) continue;
            if (error_) return {};
            s.worker = {{epoch, ++next_}, kind, pc, 0};
            return s.worker.ticket;
        }
        return {};
    }

    // Only for a failed launch where no host thread was created.
    bool cancel_unstarted(Ticket ticket) noexcept {
        Guard guard(lock_);
        auto* s = find(ticket);
        if (!s || s->thread) return false;
        *s = {};
        return true;
    }

    // A late starter still binds so drain can prove its exit. False means
    // return immediately, without executing guest code or touching the VM.
    bool bind_current(Ticket ticket) noexcept {
        Guard guard(lock_);
        auto* s = find(ticket);
        if (!s || s->thread) return false;
        HANDLE handle = nullptr;
        if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(),
                             &handle, SYNCHRONIZE, FALSE, 0)) {
            fail(GetLastError());
            return false;
        }
        s->thread = handle;
        s->worker.tid = GetCurrentThreadId();
        return accepting_;
    }

    bool checkpoint(Ticket ticket, uint32_t pc) noexcept {
        Guard guard(lock_);
        auto* s = find(ticket);
        if (!s || s->worker.tid != GetCurrentThreadId()) return false;
        s->worker.pc = pc;
        return accepting_;
    }

    // Borrowed manual-reset event. Include first in worker wait sets.
    HANDLE stop_event() const noexcept { return stop_; }

    bool request_stop(uint64_t epoch) noexcept {
        Guard guard(lock_);
        if (!epoch || epoch != epoch_ || drained_) return false;
        accepting_ = false;
        if (!SetEvent(stop_)) fail(GetLastError());
        return !error_;
    }

    // One deadline across all workers. Never drop a live handle on timeout.
    // The controller may retry drain after the blocked worker really exits.
    Report drain(uint64_t epoch, DWORD budget_ms) noexcept {
        Report report;
        const auto start = GetTickCount64();
        if (budget_ms == INFINITE || !epoch) {
            report.error = ERROR_INVALID_PARAMETER;
            return report;
        }
        for (;;) {
            if (TryAcquireSRWLockExclusive(&lock_)) {
                Guard guard(lock_, true);
                if (epoch != epoch_ || accepting_) {
                    report.error = ERROR_INVALID_STATE;
                    return report;
                }
                report.count = 0;
                for (auto& s : slots_)
                    if (s.worker.ticket && !reap(s)) report.live[report.count++] = s.worker;
                if (error_) {
                    report.error = error_;
                    return report;
                }
                if (!report.count) {
                    drained_ = true;
                    report.result = Result::drained;
                    return report;
                }
                if (GetTickCount64() - start >= budget_ms) {
                    report.result = Result::timeout;
                    return report;
                }
            } else if (GetTickCount64() - start >= budget_ms) {
                report.error = ERROR_BUSY;
                return report;
            }
            Sleep(1);
        }
    }

private:
    struct Guard {
        SRWLOCK& lock;
        explicit Guard(SRWLOCK& l, bool held = false) noexcept : lock(l) {
            if (!held) AcquireSRWLockExclusive(&lock);
        }
        ~Guard() { ReleaseSRWLockExclusive(&lock); }
    };
    struct Slot {
        Worker worker{};
        HANDLE thread = nullptr;
    };
    Slot* find(Ticket t) noexcept {
        if (t && t.epoch == epoch_)
            for (auto& s : slots_) if (s.worker.ticket.id == t.id) return &s;
        return nullptr;
    }
    void fail(DWORD code) noexcept {
        error_ = code ? code : ERROR_GEN_FAILURE;
        accepting_ = false;
        SetEvent(stop_);
    }
    bool reap(Slot& s) noexcept {
        if (!s.thread) return false;
        const DWORD state = WaitForSingleObject(s.thread, 0);
        if (state == WAIT_TIMEOUT) return false;
        if (state != WAIT_OBJECT_0) {
            fail(GetLastError());
            return false;
        }
        CloseHandle(s.thread);
        s = {};
        return true;
    }
    SRWLOCK lock_ = SRWLOCK_INIT;
    std::array<Slot, capacity> slots_{};
    HANDLE stop_;
    uint64_t epoch_ = 0, next_ = 0;
    DWORD error_ = 0;
    bool accepting_ = false, drained_ = true;
};
}
