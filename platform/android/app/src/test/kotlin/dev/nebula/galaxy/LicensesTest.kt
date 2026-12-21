// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/**
 * The Rust crates the app names under Open source licenses ("nod and N other Rust crates") and in THIRD-PARTY-NOTICES.md
 * are the crates of docs/licenses/rust-dependencies-android.txt (tools/rust_licenses.py), nod and the others.
 */
class LicensesTest {
    private val root = File("../../..")

    // Each crate's entry: a rule of 78 '=', then "<name> <version> — <license>".
    private fun crates(): List<String> {
        val lines = File(root, "docs/licenses/rust-dependencies-android.txt").readLines()
        return lines.indices.filter { lines[it] == "=".repeat(78) && it + 1 < lines.size }.map { lines[it + 1].substringBefore(' ') }
    }

    @Test
    fun theCountIsTheListsOthersBesideNod() {
        val crates = crates()
        assertTrue("nod is in the list", "nod" in crates)
        val others = crates.size - 1

        val kotlin = File("src/main/kotlin/dev/nebula/galaxy/Licenses.kt").readText()
        val shown = Regex("""Words\.row\(R\.string\.LicenseRust, (\d+)\)""").find(kotlin)?.groupValues?.get(1)?.toInt()
        assertEquals("Licenses.kt's count", others, shown)

        val notices = File(root, "THIRD-PARTY-NOTICES.md").readText().replace(Regex("\\s+"), " ")
        val noticed = Regex("""links `nod` and (\d+) other crates; their license texts are in \[docs/licenses/rust-dependencies-android\.txt\]""")
            .find(notices)?.groupValues?.get(1)?.toInt()
        assertEquals("THIRD-PARTY-NOTICES.md's count", others, noticed)
    }
}
