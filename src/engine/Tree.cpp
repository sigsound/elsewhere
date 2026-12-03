// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Tree.h"

#include <algorithm>
#include <cassert>

namespace elsewhere::engine
{
//==============================================================================
Node::Node (std::string type) : nodeType (std::move (type)) {}
Node::~Node() = default;

const std::string* Node::find (std::string_view name) const noexcept
{
    for (auto& p : props)
        if (p.name == name)
            return &p.value;

    return nullptr;
}

std::string_view Node::get (std::string_view name, std::string_view otherwise) const noexcept
{
    if (auto* v = find (name))
        return *v;

    return otherwise;
}

void Node::set (std::string_view name, std::string value, size_t position)
{
    for (auto& p : props)
    {
        if (p.name == name)
        {
            p.value = std::move (value);
            return;
        }
    }

    position = std::min (position, props.size());
    props.insert (props.begin() + (std::ptrdiff_t) position, { std::string (name), std::move (value) });
}

int Node::positionOf (std::string_view name) const noexcept
{
    for (size_t i = 0; i < props.size(); ++i)
        if (props[i].name == name)
            return (int) i;

    return -1;
}

bool Node::remove (std::string_view name)
{
    auto i = std::find_if (props.begin(), props.end(), [name] (auto& p) { return p.name == name; });

    if (i == props.end())
        return false;

    props.erase (i);
    return true;
}

Node* Node::firstChild (std::string_view type) const noexcept
{
    for (auto& k : kids)
        if (k->nodeType == type)
            return k.get();

    return nullptr;
}

int Node::indexOf (const Node& c) const noexcept
{
    for (size_t i = 0; i < kids.size(); ++i)
        if (kids[i].get() == &c)
            return (int) i;

    return -1;
}

Node& Node::insert (std::unique_ptr<Node> c, size_t index)
{
    assert (c != nullptr && c->parentNode == nullptr);
    c->parentNode = this;
    index = std::min (index, kids.size());
    kids.insert (kids.begin() + (std::ptrdiff_t) index, std::move (c));
    return *kids[index];
}

std::unique_ptr<Node> Node::take (size_t index)
{
    assert (index < kids.size());
    auto c = std::move (kids[index]);
    kids.erase (kids.begin() + (std::ptrdiff_t) index);
    c->parentNode = nullptr;
    return c;
}

void Node::move (size_t from, size_t to)
{
    assert (from < kids.size() && to < kids.size());

    if (from == to)
        return;

    auto c = std::move (kids[from]);
    kids.erase (kids.begin() + (std::ptrdiff_t) from);
    kids.insert (kids.begin() + (std::ptrdiff_t) to, std::move (c));
}

std::unique_ptr<Node> Node::clone() const
{
    auto n = std::make_unique<Node> (nodeType);
    n->props = props;
    n->kids.reserve (kids.size());

    for (auto& k : kids)
        n->insert (k->clone());

    return n;
}

bool Node::sameAs (const Node& o) const noexcept
{
    if (nodeType != o.nodeType || props != o.props || kids.size() != o.kids.size())
        return false;

    for (size_t i = 0; i < kids.size(); ++i)
        if (! kids[i]->sameAs (*o.kids[i]))
            return false;

    return true;
}

std::vector<size_t> Node::path() const
{
    std::vector<size_t> p;

    for (auto* n = this; n->parentNode != nullptr; n = n->parentNode)
        p.push_back ((size_t) n->parentNode->indexOf (*n));

    std::reverse (p.begin(), p.end());
    return p;
}

Node* Node::at (const std::vector<size_t>& p) const noexcept
{
    auto* n = const_cast<Node*> (this);

    for (auto i : p)
    {
        if (i >= n->kids.size())
            return nullptr;

        n = n->kids[i].get();
    }

    return n;
}

void Node::visit (const std::function<void (const Node&)>& fn) const
{
    fn (*this);

    for (auto& k : kids)
        k->visit (fn);
}

size_t Node::count() const noexcept
{
    size_t n = 1;

    for (auto& k : kids)
        n += k->count();

    return n;
}

//==============================================================================
Op Op::set (std::vector<size_t> p, std::string n, std::string v, size_t position)
{
    Op o;
    o.kind = Kind::set;
    o.path = std::move (p);
    o.name = std::move (n);
    o.value = std::move (v);
    o.index = position;
    return o;
}

Op Op::remove (std::vector<size_t> p, std::string n)
{
    Op o;
    o.kind = Kind::remove;
    o.path = std::move (p);
    o.name = std::move (n);
    return o;
}

Op Op::insert (std::vector<size_t> p, size_t i, std::shared_ptr<const Node> n)
{
    Op o;
    o.kind = Kind::insert;
    o.path = std::move (p);
    o.index = i;
    o.node = std::move (n);
    return o;
}

Op Op::erase (std::vector<size_t> p, size_t i)
{
    Op o;
    o.kind = Kind::erase;
    o.path = std::move (p);
    o.index = i;
    return o;
}

Op Op::move (std::vector<size_t> p, size_t from, size_t to)
{
    Op o;
    o.kind = Kind::move;
    o.path = std::move (p);
    o.index = from;
    o.to = to;
    return o;
}

std::string Op::describe() const
{
    std::string where = "/";

    for (size_t i = 0; i < path.size(); ++i)
        where += (i > 0 ? "/" : "") + std::to_string (path[i]);

    switch (kind)
    {
        case Kind::set:     return "set " + where + " " + name + "=\"" + value + "\"";
        case Kind::remove:  return "remove " + where + " " + name;
        case Kind::insert:  return "insert " + where + " [" + std::to_string (index) + "] " + (node != nullptr ? node->type() : "?");
        case Kind::erase:   return "erase " + where + " [" + std::to_string (index) + "]";
        case Kind::move:    return "move " + where + " [" + std::to_string (index) + "] to [" + std::to_string (to) + "]";
    }

    return {};
}

//==============================================================================
Tree::Tree (std::unique_ptr<Node> r) : rootNode (std::move (r))
{
    assert (rootNode != nullptr && rootNode->parent() == nullptr);
}

Tree::~Tree() = default;

std::optional<Op> Tree::apply (const Op& op)
{
    auto* n = rootNode->at (op.path);

    if (n == nullptr)
        return {};

    std::optional<Op> undo;

    switch (op.kind)
    {
        case Op::Kind::set:
        {
            if (auto* old = n->find (op.name))
            {
                if (*old == op.value)
                    return {};

                undo = Op::set (op.path, op.name, *old);
            }
            else
            {
                undo = Op::remove (op.path, op.name);
            }

            n->set (op.name, op.value, op.index);
            break;
        }

        case Op::Kind::remove:
        {
            auto* old = n->find (op.name);

            if (old == nullptr)
                return {};

            undo = Op::set (op.path, op.name, *old, (size_t) n->positionOf (op.name));
            n->remove (op.name);
            break;
        }

        case Op::Kind::insert:
        {
            if (op.node == nullptr || op.index > n->numChildren())
                return {};

            n->insert (op.node->clone(), op.index);
            undo = Op::erase (op.path, op.index);
            break;
        }

        case Op::Kind::erase:
        {
            if (op.index >= n->numChildren())
                return {};

            undo = Op::insert (op.path, op.index, std::shared_ptr<const Node> (n->take (op.index)));
            break;
        }

        case Op::Kind::move:
        {
            if (op.index >= n->numChildren() || op.to >= n->numChildren() || op.index == op.to)
                return {};

            n->move (op.index, op.to);
            undo = Op::move (op.path, op.to, op.index);
            break;
        }
    }

    for (auto* l : std::vector<Listener*> (listeners))
        l->changed (*this, op);

    return undo;
}

void Tree::reset (std::unique_ptr<Node> newRoot)
{
    assert (newRoot != nullptr && newRoot->parent() == nullptr);
    rootNode = std::move (newRoot);

    for (auto* l : std::vector<Listener*> (listeners))
        l->reset (*this);
}

void Tree::addListener (Listener* l)
{
    if (std::find (listeners.begin(), listeners.end(), l) == listeners.end())
        listeners.push_back (l);
}

void Tree::removeListener (Listener* l)
{
    listeners.erase (std::remove (listeners.begin(), listeners.end(), l), listeners.end());
}

} // namespace elsewhere::engine
