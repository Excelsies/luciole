#include "ui/controls/drop_later.h"

#include "core/deferred_call.h"
#include "render/animation/animation_manager.h"
#include "render/scene/node.h"

#include <utility>

namespace luciole {
  namespace {
    void endAnimations(const Node& node) {
      if (auto* const animations = node.animationManager()) {
        animations->cancelForOwner(&node);
      }
      for (const auto& child : node.children()) {
        endAnimations(*child);
      }
    }
  } // namespace

  void dropLater(std::unique_ptr<Node> node) {
    if (node == nullptr) {
      return;
    }
    endAnimations(*node);
    node->setAnimationManager(nullptr);
    DeferredCall::callLater([node = std::shared_ptr<Node>(std::move(node))] {});
  }

  DiscardDeferredCalls::~DiscardDeferredCalls() {
    // What goes may leave more waiting. The passes are bounded, so that the end is reached.
    for (int pass = 0; pass < 8 && !DeferredCall::takePending().empty(); ++pass) {
    }
  }
} // namespace luciole
