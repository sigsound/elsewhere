// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "Tree.h"

#include <filesystem>

namespace elsewhere::engine::Xml
{
    /**
        Reads a song (or any tree) from XML, the form Elsewhere's project files have always been
        saved in. Elements become nodes and attributes become properties, in order; text, comments,
        processing instructions and the document type are skipped, as they always have been when a
        project opens. Returns nullptr, with the reason in `error`, if the text isn't well-formed.
    */
    std::unique_ptr<Node> read (std::string_view text, std::string* error = nullptr);

    /**
        Writes a tree as XML, character for character as Elsewhere has always saved projects: a
        UTF-8 declaration, two-space indents, attributes wrapped once a line passes 60
        characters, CR LF line ends, and anything outside plain ASCII letters, digits and common
        punctuation written as a character reference.
    */
    std::string write (const Node&);

    /** Reads an XML file; nullptr with the reason in `error` if it can't be read or parsed. */
    std::unique_ptr<Node> readFile (const std::filesystem::path&, std::string* error = nullptr);

    /** Writes an XML file, through a temporary file beside it so a failed write never leaves
        half a project. */
    bool writeFile (const Node&, const std::filesystem::path&, std::string* error = nullptr);
}
