#pragma once

#include "Location.hpp"
#include "Node.hpp"
#include "Operand.hpp"
#include "PrintOptions.hpp"
#include <cassert>
#include <cstdint>
#include <map>
#include <utility>

namespace shader::ir {
struct NodeImpl;
struct CloneMap;
class NameStorage;
class Context;

// namespace debug {
// [[gnu::used, gnu::noinline]] void dump(Node object);
// [[gnu::used, gnu::noinline]] void dump(NodeImpl *object);
// } // namespace debug

struct CloneMap {
  virtual ~CloneMap() = default;

  std::map<Node, Node> overrides;
  void setOverride(Node from, Node to) { overrides[from] = to; }
  Node getOverride(Node from) {
    if (auto it = overrides.find(from); it != overrides.end()) {
      return it->second;
    }
    return {};
  }
  virtual Node getOrClone(Context &context, Node node, bool isOperand) {
    // if (auto it = overrides.find(node); it != overrides.end()) {
    //   return it->second;
    // }

    // return getOrCloneImpl(context, node, isOperand);

    if (node == nullptr) {
      return node;
    }

    auto [it, inserted] = overrides.insert({node, nullptr});

    if (inserted) {
      it->second = getOrCloneImpl(context, node, isOperand);
      overrides[it->second] = it->second;
    }

    return it->second;
  }

  virtual Node getOrCloneImpl(Context &context, Node node, bool isOperand);
};

// Set by Context::create for the node it is about to construct: the serial
// must be in place before the constructor registers the node as a user of its
// operands.
inline thread_local std::uint64_t g_nextNodeSerial = 0;

struct NodeImpl {
  Location location;
  // Creation order within its Context. Containers of nodes are ordered and
  // hashed by it instead of by address, so converting the same guest shader
  // gives the same SPIR-V on every run (needed to cache compiled shaders).
  std::uint64_t serial = std::exchange(g_nextNodeSerial, 0);
  virtual ~NodeImpl() = default;

  void setLocation(Location newLocation) { location = newLocation; }
  Location getLocation() const { return location; }

  virtual void print(std::ostream &os, NameStorage &ns,
                     const PrintOptions &opts) const = 0;
  virtual Node clone(Context &context, CloneMap &map) const = 0;
};
} // namespace shader::ir
