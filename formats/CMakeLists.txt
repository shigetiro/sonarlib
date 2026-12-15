# SPDX-License-Identifier: GPL-3.0-or-later
# Console data formats: each module decodes console encodings into plain data or core objects.
# Cross-platform/cross-gen formats live directly under formats/; console-specific formats live under formats/<system>/.
add_subdirectory(afs)
add_subdirectory(prs)
add_subdirectory(sfd)
add_subdirectory(yaz0)
add_subdirectory(gc)
