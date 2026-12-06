// Copyright (C) 2026 Fuzz LLC
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace elsewhere::engine
{
//==============================================================================
/** One property of a node. Values are kept as the text the project file holds, so a song reads
    and writes back exactly as it was; typed access is built on top of this. */
struct Property
{
    std::string name, value;

    bool operator== (const Property&) const = default;
};

//==============================================================================
/**
    One node of a song: a type ("EDIT", "TRACK", "MIDICLIP" ...), its properties in the order
    they were first set, and its children in order. This is the structure the project file
    already has, so every project opens as it is.

    Properties keep their place when they're changed; a new or re-added one goes on the end.
    That's how the file has always ordered them, so a file written back comes out the same.

    A node owns its children. Use these calls to build a tree; once a tree is live (being played,
    edited, listened to), change it through Tree::apply so its listeners and history hear of it.
*/
class Node
{
public:
    explicit Node (std::string type);
    ~Node();

    Node (const Node&) = delete;
    Node& operator= (const Node&) = delete;

    const std::string& type() const noexcept                { return nodeType; }
    bool hasType (std::string_view t) const noexcept        { return nodeType == t; }

    //==============================================================================
    const std::vector<Property>& properties() const noexcept    { return props; }

    bool has (std::string_view name) const noexcept         { return find (name) != nullptr; }

    /** The property's value, or nullptr if the node doesn't have it. */
    const std::string* find (std::string_view name) const noexcept;

    /** The property's value, or `otherwise` if the node doesn't have it. */
    std::string_view get (std::string_view name, std::string_view otherwise = {}) const noexcept;

    /** Sets a property: in place if the node has it, otherwise on the end (or at `position`,
        if that's within the properties it has). */
    void set (std::string_view name, std::string value, size_t position = size_t (-1));

    /** Where a property is among the node's properties, or -1. */
    int positionOf (std::string_view name) const noexcept;

    /** Removes a property; false if the node didn't have it. */
    bool remove (std::string_view name);

    //==============================================================================
    size_t numChildren() const noexcept                     { return kids.size(); }
    Node& child (size_t index) const noexcept               { return *kids[index]; }
    Node* parent() const noexcept                           { return parentNode; }

    /** The first child of a type, or nullptr. */
    Node* firstChild (std::string_view type) const noexcept;

    /** Where a child is among this node's children, or -1. */
    int indexOf (const Node& child) const noexcept;

    /** Adds a child at an index (or on the end if the index is out of range) and returns it. */
    Node& insert (std::unique_ptr<Node> child, size_t index = size_t (-1));

    /** Takes a child out, handing it back. */
    std::unique_ptr<Node> take (size_t index);

    /** Moves a child to another place among its siblings. */
    void move (size_t from, size_t to);

    //==============================================================================
    /** A deep copy, with no parent. */
    std::unique_ptr<Node> clone() const;

    /** The same type, properties (in the same order) and children, all the way down. */
    bool sameAs (const Node& other) const noexcept;

    /** The child indices that lead from the root of this node's tree to it. */
    std::vector<size_t> path() const;

    /** The node a path leads to from here, or nullptr. */
    Node* at (const std::vector<size_t>& path) const noexcept;

    /** Calls fn for this node and everything under it, parents before children. */
    void visit (const std::function<void (const Node&)>& fn) const;

    /** How many nodes this is, counting itself and everything under it. */
    size_t count() const noexcept;

private:
    std::string nodeType;
    std::vector<Property> props;
    std::vector<std::unique_ptr<Node>> kids;
    Node* parentNode = nullptr;
};

//==============================================================================
/**
    One change to a tree. Every change to a live song is one of these, which is what undo,
    collaboration and anything listening for changes all work from.

    `path` leads from the root to the node changed: for a property, the node itself; for a
    child, its parent.
*/
struct Op
{
    enum class Kind
    {
        set,        ///< set property `name` to `value` (a new one goes on the end, or at `index` if that's in range)
        remove,     ///< remove property `name`
        insert,     ///< insert a copy of `node` as child `index`
        erase,      ///< remove child `index`
        move        ///< move child `index` to `to`
    };

    Kind kind = Kind::set;
    std::vector<size_t> path;
    std::string name, value;
    size_t index = size_t (-1), to = 0;
    std::shared_ptr<const Node> node;

    /** Whatever the change came from, for something mirroring the tree to put back as it was
        (a node it removed, say, rather than a copy). The engine doesn't look at it. */
    std::shared_ptr<const void> source;

    static Op set (std::vector<size_t> path, std::string name, std::string value, size_t position = size_t (-1));
    static Op remove (std::vector<size_t> path, std::string name);
    static Op insert (std::vector<size_t> path, size_t index, std::shared_ptr<const Node> node);
    static Op erase (std::vector<size_t> path, size_t index);
    static Op move (std::vector<size_t> path, size_t from, size_t to);

    /** A line describing the change, for logs and test reports. */
    std::string describe() const;
};

//==============================================================================
/**
    A live song: a root node that changes only through operations, with listeners told of each
    one after it's made.
*/
class Tree
{
public:
    explicit Tree (std::unique_ptr<Node> root);
    ~Tree();

    const Node& root() const noexcept       { return *rootNode; }

    /** Makes a change. Returns the operation that undoes it exactly (a removed property goes back
        where it was), or nothing if it couldn't be made
        (the path or index doesn't exist) or changed nothing (setting a property to the value it
        already has, removing one the node doesn't have). */
    std::optional<Op> apply (const Op&);

    /** Swaps in a whole new root, as when a song is reloaded. */
    void reset (std::unique_ptr<Node> newRoot);

    //==============================================================================
    struct Listener
    {
        virtual ~Listener() = default;

        /** After a change has been made. */
        virtual void changed (const Tree&, const Op&) {}

        /** After the whole root has been replaced. */
        virtual void reset (const Tree&) {}
    };

    void addListener (Listener* l);
    void removeListener (Listener* l);

private:
    std::unique_ptr<Node> rootNode;
    std::vector<Listener*> listeners;
};

} // namespace elsewhere::engine
