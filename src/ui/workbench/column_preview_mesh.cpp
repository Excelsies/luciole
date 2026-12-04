#include "ui/workbench/column_preview_mesh.h"

#include "fs/background_job.h"
#include "fs/cancel_token.h"
#include "i18n/i18n.h"
#include "thumbnails/mesh_preview.h"
#include "ui/controls/mesh_view.h"
#include "ui/workbench/column_preview_view.h"

#include <utility>

namespace luciole {
  namespace {
    constexpr std::string_view kLoadingKey = "ui.miller-view.loading";
    constexpr std::string_view kModelUnreadableKey = "ui.column-preview-loads.this-model-could-not-be-read";
    constexpr std::string_view kModelKindKey = "ui.column-preview-loads.3d-model";
    constexpr std::string_view kReadErrorKey = "thumbnails.preview-service.read-error";

    // A model read in the helper, shown in the orbit view.
    class MeshLoad final : public ColumnPreviewLoad {
    public:
      MeshLoad(ColumnPreviewView& view, const ColumnPreviewRequest& request, std::function<void()> frameNeeded)
          : ColumnPreviewLoad(view, std::move(frameNeeded)), m_scale(request.scale) {
        m_view.showMessage(i18n::tr(kLoadingKey));
        runJob<MeshPreview>(
            m_token,
            [location = request.entry.location(), token = m_token, as = request.meshAs] {
              return loadMeshPreview(location, token, as);
            },
            [this, alive = lifetime()](JobResult<MeshPreview> mesh) {
              if (!alive.expired()) {
                arrived(std::move(mesh));
              }
            }
        );
      }
      ~MeshLoad() override { m_token.cancel(); }
      MeshLoad(const MeshLoad&) = delete;
      MeshLoad& operator=(const MeshLoad&) = delete;
      MeshLoad(MeshLoad&&) = delete;
      MeshLoad& operator=(MeshLoad&&) = delete;

      void setSize(float /*textSize*/, float scale) override {
        m_scale = scale;
        if (m_mesh != nullptr) {
          m_mesh->setPreviewScale(scale);
        }
      }

    private:
      void arrived(JobResult<MeshPreview> mesh) {
        if (!mesh) {
          fail(i18n::tr(kModelUnreadableKey), i18n::tr(kReadErrorKey));
        } else if (!*mesh) {
          fail(
              mesh->error(),
              mesh->error() == i18n::tr(kMeshCompressedKey) ? i18n::tr("ui.column-preview-content.unsupported")
                                                            : i18n::tr(kReadErrorKey)
          );
        } else {
          auto made = std::make_unique<MeshView>();
          m_mesh = made.get();
          made->setGeometry(**mesh);
          made->setPreviewScale(m_scale);
          m_facts.triangles = (**mesh)->triangleCount();
          m_view.setContent(std::move(made));
          m_view.setKind(i18n::tr(kModelKindKey));
          m_status = ColumnPreviewStatus::Shown;
        }
        needFrame();
      }

      CancelToken m_token;
      MeshView* m_mesh = nullptr;
      float m_scale;
    };
  } // namespace

  std::unique_ptr<ColumnPreviewLoad>
  startMeshLoad(ColumnPreviewView& view, const ColumnPreviewRequest& request, std::function<void()> frameNeeded) {
    return std::make_unique<MeshLoad>(view, request, std::move(frameNeeded));
  }
} // namespace luciole
