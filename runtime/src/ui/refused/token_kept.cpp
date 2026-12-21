// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Refused: the token a host is lent, kept for later.
#include "galaxy/ui/commit_token.h"

struct Host {
    explicit Host(const galaxy::ui::CommitToken& token) : kept(token) {}
    galaxy::ui::CommitToken kept;
};
