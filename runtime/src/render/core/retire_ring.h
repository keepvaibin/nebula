// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// What a renderer gives up while frames in flight may still read it, kept for each frame slot until that slot's fence
// has passed (FRAME-MODEL 2.1 rule 1: nothing waits for the GPU inside a frame). An owner is any movable object whose
// destruction frees the resource: a ComPtr, a shared_ptr, a function that destroys a Vulkan handle. retire(slot, ...)
// keeps it with the slot the renderer is recording; release(slot) destroys that slot's owners, oldest first, and the
// renderer calls it right after its wait for the slot's fence, before anything of the new frame is retired. An owner
// retired with Release::Worker (a GPU allocation, whose release takes the driver 1 to 2 ms) is handed by release(slot,
// hand) to `hand` (the release worker's queue, release_worker.h) with the slot's other worker owners in one call; the
// rest are destroyed on the calling thread. release_all() destroys everything on the calling thread: for a whole-GPU
// wait (a device restart, shutdown), after the worker's queue is done. The ring holds no GPU type and never looks at a
// fence itself. Render thread only. Header-only: retire_ring_tests.cpp.

#include <cstdint>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

namespace galaxy::render::core {

class RetireRing {
public:
    enum class Release : std::uint8_t { Here, Worker };

    explicit RetireRing(unsigned slots) : slots_(slots) {}
    RetireRing(const RetireRing&) = delete;
    RetireRing& operator=(const RetireRing&) = delete;
    ~RetireRing() { release_all(); }

    // Keeps `owner` until slot `slot` is next released; `bytes` is what it holds (the video-memory log adds it up).
    template <class Owner>
    void retire(unsigned slot, Owner&& owner, std::uint64_t bytes = 0u, Release where = Release::Here) {
        using Held = Holder<std::decay_t<Owner>>;
        slots_[slot].push_back(Entry{std::make_unique<Held>(std::forward<Owner>(owner)), bytes, where});
        bytes_ += bytes;
    }

    // Destroys slot `slot`'s owners, oldest first.
    void release(unsigned slot) {
        release(slot, [](auto&& destroy) { destroy(); });
    }

    // Destroys slot `slot`'s owners: the Release::Worker ones by one call of `hand` with a function that destroys them,
    // oldest first; the others here, oldest first.
    template <class Hand>
    void release(unsigned slot, Hand&& hand) {
        // Taken out first: an owner's destruction may retire another, which waits for the slot's next release.
        std::vector<Entry> taken;
        taken.swap(slots_[slot]);
        std::vector<std::unique_ptr<Base>> later;
        for (Entry& entry : taken) {
            bytes_ -= entry.bytes;
            if (entry.where == Release::Worker) {
                later.push_back(std::move(entry.owner));
            } else {
                entry.owner.reset();
            }
        }
        if (!later.empty()) {
            auto held = std::make_shared<std::vector<std::unique_ptr<Base>>>(std::move(later));
            hand([held] {
                for (std::unique_ptr<Base>& owner : *held) {
                    owner.reset();
                }
            });
        }
        // The slot keeps its room for its next frame: one that retires as many allocates only the owners' holders.
        taken.clear();
        if (slots_[slot].empty()) {
            slots_[slot].swap(taken);
        }
    }

    void release_all() {
        for (unsigned slot = 0; slot < slots_.size(); ++slot) {
            release(slot);
        }
    }

    [[nodiscard]] std::uint64_t bytes() const noexcept { return bytes_; }
    [[nodiscard]] std::size_t count() const noexcept {
        std::size_t total = 0u;
        for (const std::vector<Entry>& list : slots_) {
            total += list.size();
        }
        return total;
    }

private:
    struct Base {
        virtual ~Base() = default;
    };
    template <class T>
    struct Holder final : Base {
        explicit Holder(T&& value) : owner(std::move(value)) {}
        explicit Holder(const T& value) : owner(value) {}
        ~Holder() override {
            if constexpr (std::is_invocable_v<T&>) {
                owner();  // a function that frees what it names
            }
        }
        T owner;
    };
    struct Entry {
        std::unique_ptr<Base> owner;
        std::uint64_t bytes = 0u;
        Release where = Release::Here;
    };
    std::vector<std::vector<Entry>> slots_;
    std::uint64_t bytes_ = 0u;
};

}  // namespace galaxy::render::core
