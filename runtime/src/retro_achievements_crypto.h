// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// ChaCha20-Poly1305 (RFC 8439) for "Sign in with your phone": the phone's page is served over plain HTTP, where a browser
// gives no WebCrypto, so the page and the game each carry the cipher. The key travels in the QR code alone.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace galaxy::retro {

using Key = std::array<std::uint8_t, 32>;
using Nonce = std::array<std::uint8_t, 12>;

// `sealed` is the ciphertext followed by the 16-byte tag.
[[nodiscard]] std::string seal(const Key& key, const Nonce& nonce, std::span<const std::uint8_t> aad, std::string_view plain);
// Nothing unless the tag is the one the key makes.
[[nodiscard]] std::optional<std::string> open(const Key& key, const Nonce& nonce, std::span<const std::uint8_t> aad,
                                              std::string_view sealed);

// Overwrites in a way the compiler does not drop, then empties.
void wipe(std::string& secret);

}  // namespace galaxy::retro
