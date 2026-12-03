// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "CoreTests.h"
#include "Tree.h"
#include "TreeXml.h"

#include <random>

namespace elsewhere::engine::CoreTests
{
namespace
{
    struct Checks
    {
        std::ostream& log;
        int failures = 0;

        void check (const std::string& what, bool ok, const std::string& detail = {})
        {
            log << "CHECK " << what << ": " << (ok ? "OK" : "FAIL") << (detail.empty() ? "" : "  (" + detail + ")") << std::endl;
            if (! ok) ++failures;
        }
    };

    //==============================================================================
    struct Random
    {
        std::mt19937 rng;

        explicit Random (uint32_t seed) : rng (seed) {}

        size_t below (size_t n)     { return n == 0 ? 0 : std::uniform_int_distribution<size_t> (0, n - 1) (rng); }
        bool chance (double p)      { return std::uniform_real_distribution<double> (0, 1) (rng) < p; }

        std::string name()
        {
            static const char* names[] = { "id", "name", "start", "length", "colour", "volume", "type", "source", "elsewhereBus", "x" };
            return names[below (std::size (names))];
        }

        std::string type()
        {
            static const char* types[] = { "TRACK", "AUDIOCLIP", "MIDICLIP", "NOTE", "PLUGIN", "AUTOMATIONCURVE", "TAKE" };
            return types[below (std::size (types))];
        }

        /** Text with the characters that need care: markup, quotes, line ends, tabs, and
            characters beyond ASCII. */
        std::string value()
        {
            static const char* pieces[] = { "0.5", "Lead Vox", "a&b", "<x>", "\"quoted\"", "it's", "line\r\nbreak", "tab\there",
                                            "caf\xc3\xa9", "\xe2\x99\xab", "\xf0\x9f\x8e\xb8", "", " ", "100%", "#ff8800", "a=b;c" };
            std::string s;

            for (size_t n = 1 + below (3); n-- > 0;)
                s += pieces[below (std::size (pieces))];

            return s;
        }

        std::unique_ptr<Node> tree (int depth)
        {
            auto n = std::make_unique<Node> (type());

            for (size_t i = below (5); i-- > 0;)
                n->set (name(), value());

            if (depth > 0)
                for (size_t i = below (4); i-- > 0;)
                    n->insert (tree (depth - 1));

            return n;
        }

        /** Any node in the tree. */
        const Node& anyNode (const Node& root)
        {
            std::vector<const Node*> all;
            root.visit ([&all] (const Node& n) { all.push_back (&n); });
            return *all[below (all.size())];
        }

        Op op (const Node& root)
        {
            auto& n = anyNode (root);
            const auto path = n.path();

            switch (below (5))
            {
                case 0:  return Op::set (path, name(), value());
                case 1:  return Op::remove (path, n.properties().empty() ? name() : n.properties()[below (n.properties().size())].name);
                case 2:  return Op::insert (path, below (n.numChildren() + 1), std::shared_ptr<const Node> (tree (1)));
                case 3:  return Op::erase (path, below (n.numChildren() + 1));
                default: return Op::move (path, below (n.numChildren()), below (n.numChildren()));
            }
        }
    };

    //==============================================================================
    void nodeChecks (Checks& c)
    {
        Node n ("TRACK");
        n.set ("id", "1");
        n.set ("name", "Bass");
        n.set ("colour", "ff0000");
        n.set ("name", "Keys");
        c.check ("node: a changed property keeps its place", n.properties()[1] == Property { "name", "Keys" } && n.properties().size() == 3);

        n.remove ("id");
        n.set ("id", "1");
        c.check ("node: a removed property comes back on the end", n.properties().back().name == "id" && n.properties().front().name == "name");
        c.check ("node: get with a fallback", n.get ("name") == "Keys" && n.get ("nope", "x") == "x" && ! n.has ("nope"));

        auto& clip = n.insert (std::make_unique<Node> ("MIDICLIP"));
        auto& seq = clip.insert (std::make_unique<Node> ("SEQUENCE"));
        seq.insert (std::make_unique<Node> ("NOTE"));
        auto& note = seq.insert (std::make_unique<Node> ("NOTE"), 0);
        note.set ("p", "60");
        c.check ("node: paths lead back to the node", note.path() == std::vector<size_t> { 0, 0, 0 } && n.at ({ 0, 0, 0 }) == &note && n.at ({ 0, 5 }) == nullptr);
        c.check ("node: parents", note.parent() == &seq && seq.parent() == &clip && clip.parent() == &n);

        auto copy = n.clone();
        c.check ("node: a copy is the same", copy->sameAs (n) && copy->count() == 5);
        copy->at ({ 0, 0, 1 })->set ("p", "61");
        c.check ("node: a changed copy isn't", ! copy->sameAs (n));

        seq.move (0, 1);
        c.check ("node: moving a child", seq.indexOf (note) == 1);
    }

    void opChecks (Checks& c)
    {
        Random r (1234);

        for (int round = 0; round < 50; ++round)
        {
            auto start = r.tree (4);
            Tree tree (start->clone());

            struct Counter : Tree::Listener
            {
                size_t n = 0;
                void changed (const Tree&, const Op&) override  { ++n; }
            } counter;

            tree.addListener (&counter);

            std::vector<Op> done, undos;

            for (int i = 0; i < 200; ++i)
            {
                auto op = r.op (tree.root());

                if (auto undo = tree.apply (op))
                {
                    done.push_back (op);
                    undos.push_back (*undo);
                }
            }

            auto end = tree.root().clone();

            for (auto u = undos.rbegin(); u != undos.rend(); ++u)
                tree.apply (*u);

            const bool undone = tree.root().sameAs (*start);

            for (auto& op : done)
                tree.apply (op);

            const bool redone = tree.root().sameAs (*end);
            tree.removeListener (&counter);

            if (! undone || ! redone || counter.n != done.size() * 3)
            {
                c.check ("ops: random changes undo and redo exactly (round " + std::to_string (round) + ")", false,
                         "undone " + std::to_string (undone) + ", redone " + std::to_string (redone));
                return;
            }
        }

        c.check ("ops: 50 rounds of 200 random changes undo and redo exactly, and listeners hear each", true);

        Tree tree (std::make_unique<Node> ("EDIT"));
        tree.apply (Op::set ({}, "a", "1"));
        c.check ("ops: setting a value it already has changes nothing", ! tree.apply (Op::set ({}, "a", "1")).has_value());
        c.check ("ops: removing what isn't there changes nothing", ! tree.apply (Op::remove ({}, "b")).has_value());
        c.check ("ops: a path that doesn't exist changes nothing", ! tree.apply (Op::set ({ 3 }, "a", "1")).has_value());
        c.check ("ops: an index past the end changes nothing", ! tree.apply (Op::erase ({}, 0)).has_value()
                                                                  && ! tree.apply (Op::insert ({}, 1, std::make_shared<Node> ("X"))).has_value());
    }

    //==============================================================================
    void xmlChecks (Checks& c)
    {
        constexpr const char* header = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n\r\n";

        {
            Node n ("EDIT");
            c.check ("xml: an empty node", Xml::write (n) == std::string (header) + "<EDIT/>\r\n");
        }

        {
            Node n ("A");
            n.set ("v", "a&b <c> \"d\" it's\r\n\tcaf\xc3\xa9 \xe2\x99\xab \xf0\x9f\x8e\xb8 x>y");
            const auto expected = std::string (header)
                + "<A v=\"a&amp;b &lt;c&gt; &quot;d&quot; it's&#13;&#10;&#9;caf&#233; &#9835; &#127928; x&gt;y\"/>\r\n";
            c.check ("xml: characters are escaped as they've always been", Xml::write (n) == expected, Xml::write (n) == expected ? "" : Xml::write (n));
        }

        {
            Node n ("TRACK");
            n.set ("id", "1001");
            n.set ("name", "Lead vocal, double tracked");
            n.set ("colour", "ff8800ff");
            n.set ("height", "77.5");
            auto& clip = n.insert (std::make_unique<Node> ("AUDIOCLIP"));
            clip.set ("name", "take 1");
            n.insert (std::make_unique<Node> ("PLUGIN")).set ("type", "volume");

            const auto expected = std::string (header)
                + "<TRACK id=\"1001\" name=\"Lead vocal, double tracked\" colour=\"ff8800ff\"\r\n"
                  "       height=\"77.5\">\r\n"
                  "  <AUDIOCLIP name=\"take 1\"/>\r\n"
                  "  <PLUGIN type=\"volume\"/>\r\n"
                  "</TRACK>\r\n";
            c.check ("xml: indents, and wraps attributes after 60 characters", Xml::write (n) == expected, Xml::write (n) == expected ? "" : Xml::write (n));
        }

        {
            const char* text = "\xef\xbb\xbf<?xml version=\"1.0\"?>\n<!-- a comment -->\n<!DOCTYPE edit [ <!ENTITY x \"y\"> ]>\n"
                               "<EDIT a='single &AMP; &#x41;&#66;' b = \"2\" a=\"last\">\n  text <![CDATA[ <NOT/> ]]> <?pi?>\n"
                               "  <TRACK/><!-- --><TRACK n=\"&unknown;\"></TRACK>\n</EDIT>\n<!-- after -->";
            std::string error;
            auto n = Xml::read (text, &error);
            c.check ("xml: reads past a BOM, declaration, comments, a DOCTYPE, text, CDATA and processing instructions",
                     n != nullptr && n->numChildren() == 2 && n->child (1).get ("n") == "&unknown;", error);

            if (n != nullptr)
                c.check ("xml: entities, character references, single quotes, and a repeated attribute keeps its place with its last value",
                         n->properties() == std::vector<Property> { { "a", "last" }, { "b", "2" } });
        }

        for (auto* bad : { "<A>", "<A></B>", "<A x=\"1></A>", "<A x=1/>", "", "  ", "<A x=\"&#xZZ;\"/>", "<A x=\"&#99999999;\"/>" })
        {
            std::string error;
            auto n = Xml::read (bad, &error);
            c.check ("xml: refuses " + std::string (*bad == 0 ? "an empty document" : bad), n == nullptr && ! error.empty(), error);
        }

        Random r (99);
        bool same = true;

        for (int i = 0; i < 300 && same; ++i)
        {
            auto t = r.tree (5);
            auto back = Xml::read (Xml::write (*t));
            same = back != nullptr && back->sameAs (*t) && Xml::write (*back) == Xml::write (*t);
        }

        c.check ("xml: 300 random trees read back the same as they were written", same);
    }
}

int run (std::ostream& log)
{
    Checks c { log };
    nodeChecks (c);
    opChecks (c);
    xmlChecks (c);
    return c.failures;
}

} // namespace elsewhere::engine::CoreTests
