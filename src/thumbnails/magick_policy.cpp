#include "thumbnails/magick_picture.h"

namespace luciole {
  // Everything denied, then the readers in use (JNG holds a PNG and a JPEG) and the one writer. The writer is PAM,
  // which ImageMagick also checks under the name of its module, PNM. On 7.1.2-38 that rule makes PAM and PNM writable;
  // PPM, PGM, PBM and PFM stay refused. The helper's output is a fixed `pam:-`, so nothing can choose PNM; older
  // releases may check only the module name and so allow the others too. Delegates, filters
  // and the forms that read a list of names or run a command are denied; the limits are the sandbox's own. The list
  // length is the most layers a Photoshop file may hold: ImageMagick counts them against it before it reads the first
  // scene only, which is all that is asked for.
  std::string_view magickPolicy() {
    return R"(<policymap>
  <policy domain="resource" name="memory" value="256MiB"/>
  <policy domain="resource" name="map" value="256MiB"/>
  <policy domain="resource" name="area" value="128MP"/>
  <policy domain="resource" name="disk" value="0"/>
  <policy domain="resource" name="time" value="5"/>
  <policy domain="resource" name="thread" value="1"/>
  <policy domain="resource" name="width" value="16KP"/>
  <policy domain="resource" name="height" value="16KP"/>
  <policy domain="resource" name="list-length" value="8192"/>
  <policy domain="resource" name="file" value="16"/>
  <policy domain="system" name="max-memory-request" value="256MiB"/>
  <policy domain="system" name="max-profile-size" value="1MiB"/>
  <policy domain="delegate" rights="none" pattern="*"/>
  <policy domain="filter" rights="none" pattern="*"/>
  <policy domain="path" rights="none" pattern="@*"/>
  <policy domain="path" rights="none" pattern="|*"/>
  <policy domain="coder" rights="none" pattern="*"/>
  <policy domain="coder" rights="read" pattern="{PSD,JNG,MIFF,PCD,PICT,TIFF,PNG,JPEG}"/>
  <policy domain="coder" rights="write" pattern="{PAM,PNM}"/>
</policymap>
)";
  }
} // namespace luciole
