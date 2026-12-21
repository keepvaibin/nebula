// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The I/O thread's pass over the sockets it did not poll (luma_net.cpp io_loop): each socket of the list that is not in
// `polled` gets its turn. A turn may add to the list (a listener's turn accepts: accept_pipe_locked, and a stream
// listener's in turn_locked), which may move the list's storage, so the pass holds no iterator or pointer into it across
// a turn: it reads the list by index, and those a turn adds get their turn in the same pass. A range-for here read a
// socket pointer from the list's old storage after an accept moved it (net/2705-ipc's crash, final gate 12-07).
#pragma once

#include <algorithm>
#include <cstddef>

namespace galaxy::luma_net {

template <class Sockets, class Polled, class Turn>
void turn_unpolled(Sockets& sockets, const Polled& polled, Turn&& turn) {
    for (std::size_t i = 0; i < sockets.size(); i++) {
        auto* socket = sockets[i];
        if (std::find(polled.begin(), polled.end(), socket) == polled.end()) {
            turn(socket);
        }
    }
}

}  // namespace galaxy::luma_net
