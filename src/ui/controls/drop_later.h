#pragma once

#include <memory>

class Node;

namespace luciole {
  // Destroys a node that was taken out of its scene once the call that led to it is over, as the node may be what is
  // calling. The scene may be gone by then, so the node's animations end now.
  void dropLater(std::unique_ptr<Node> node);

  // Where it goes out of scope, what still waits to run goes without running. A dropped node waits until then when the
  // main loop has ended, and it lets go of textures: this stands after what draws, so that it goes before it.
  struct DiscardDeferredCalls {
    DiscardDeferredCalls() = default;
    DiscardDeferredCalls(const DiscardDeferredCalls&) = delete;
    DiscardDeferredCalls& operator=(const DiscardDeferredCalls&) = delete;
    ~DiscardDeferredCalls();
  };
} // namespace luciole
