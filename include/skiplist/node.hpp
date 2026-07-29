#pragma once

#include <vector>

namespace skiplist {

// three kinds of node. head and tail are sentinel nodes, they hold no
// real key or value, they just mark the start and end of the list.
// this way we dont need a special "minimum" or "maximum" key value
// for types that dont have one.
enum class NodeType { HEAD, NORMAL, TAIL };

// K and V need to be default constructible, because head and tail
// nodes construct a key and value even though they never use them.
template <typename K, typename V>
struct Node {
    NodeType type;
    K key;
    V value;
    int top_level; // node lives on levels 0..top_level
    std::vector<Node*> next; // size is top_level + 1

    // normal node constructor
    Node(K k, V v, int level)
        : type(NodeType::NORMAL),
          key(std::move(k)),
          value(std::move(v)),
          top_level(level),
          next(static_cast<size_t>(level) + 1, nullptr) {}

    // sentinel node constructor (head or tail), sized to hold max_level slots
    Node(NodeType sentinel_type, int max_level)
        : type(sentinel_type),
          key(K{}),
          value(V{}),
          top_level(max_level),
          next(static_cast<size_t>(max_level) + 1, nullptr) {}

    bool is_head() const { return type == NodeType::HEAD; }
    bool is_tail() const { return type == NodeType::TAIL; }
};

} // namespace skiplist
