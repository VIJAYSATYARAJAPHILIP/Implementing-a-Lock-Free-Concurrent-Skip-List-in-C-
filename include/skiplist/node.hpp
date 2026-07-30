#pragma once

#include <vector>

namespace skiplist {

// Head and tail are sentinels. Using a type tag instead of a real key
// means K does not need a "smallest" or "biggest" value.
enum class NodeType { HEAD, NORMAL, TAIL };

// K and V must be default constructible, the sentinels still build one
// of each even though nothing reads them.
template <typename K, typename V>
struct Node {
    NodeType type;
    K key;
    V value;
    int top_level; // node lives on levels 0..top_level
    std::vector<Node*> next; // size is top_level + 1

    Node(K k, V v, int level)
        : type(NodeType::NORMAL),
          key(std::move(k)),
          value(std::move(v)),
          top_level(level),
          next(static_cast<size_t>(level) + 1, nullptr) {}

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
