// funacan - Libretro core for the Funtech Super A'Can
// Copyright (C) 2026 Grgo Ružičanin and funacan contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Small symmetric binary serializer used by save states.
#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <vector>

namespace funacan {

struct StateIO {
    bool loading = false;
    bool ok = true;
    std::vector<uint8_t> buf;
    size_t pos = 0;

    StateIO() = default;
    StateIO(const uint8_t* payload, size_t size)
        : loading(true), input_(payload), input_size_(size) {}

    size_t size() const { return input_ ? input_size_ : buf.size(); }

    void bytes(void* p, size_t n) {
        if (loading) {
            if (!ok || pos > size() || n > size() - pos) {
                ok = false;
                return;
            }
            std::memcpy(p, (input_ ? input_ : buf.data()) + pos, n);
            pos += n;
        } else {
            const uint8_t* c = static_cast<const uint8_t*>(p);
            buf.insert(buf.end(), c, c + n);
        }
    }

    template <class T>
    void pod(T& v) {
        static_assert(std::is_trivially_copyable<T>::value,
                      "StateIO::pod requires a trivially copyable type");
        static_assert(!std::is_pointer<T>::value, "host pointers are not state");
        bytes(&v, sizeof(T));
    }

    void pod(bool& v) {
        uint8_t byte = loading ? 0 : static_cast<uint8_t>(v);
        pod(byte);
        if (loading && ok) {
            ok = byte <= 1;
            v = byte == 1;
        }
    }

    void require(bool condition) { ok = ok && condition; }

    template <class T, size_t N>
    void array(T (&v)[N]) {
        bytes(v, sizeof(T) * N);
    }

    template <class T, size_t N>
    void array(std::array<T, N>& v) {
        bytes(v.data(), sizeof(T) * N);
    }

    void skip(size_t n) {
        if (loading) {
            if (!ok || pos > size() || n > size() - pos) {
                ok = false;
                return;
            }
            pos += n;
        } else {
            buf.insert(buf.end(), n, 0);
        }
    }

private:
    const uint8_t* input_ = nullptr;
    size_t input_size_ = 0;
};

} // namespace funacan
