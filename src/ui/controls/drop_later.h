#pragma once

#include <memory>

class Node;

namespace luciole {
  // Destroys a node that was taken out of its scene once the call that led to it is over, as the node may be what is
  // calling. The scene may be gone by then, so the node's animations end now.
  void dropLater(std::unique_ptr<Node> node);
} // namespace luciole
