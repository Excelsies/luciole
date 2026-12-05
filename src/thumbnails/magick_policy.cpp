#include "thumbnails/magick_picture.h"

namespace luciole {
  // Everything denied, then the readers in use (JNG holds a PNG and a JPEG) and the one writer. Delegates, filters and
  // the forms that read a list of names or run a command are denied; the limits are the sandbox's own.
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
  <policy domain="resource" name="list-length" value="8"/>
  <policy domain="resource" name="file" value="16"/>
  <policy domain="system" name="max-memory-request" value="256MiB"/>
  <policy domain="system" name="max-profile-size" value="1MiB"/>
  <policy domain="delegate" rights="none" pattern="*"/>
  <policy domain="filter" rights="none" pattern="*"/>
  <policy domain="path" rights="none" pattern="@*"/>
  <policy domain="path" rights="none" pattern="|*"/>
  <policy domain="coder" rights="none" pattern="*"/>
  <policy domain="coder" rights="read" pattern="{PSD,JNG,MIFF,PCD,PICT,TIFF,PNG,JPEG}"/>
  <policy domain="coder" rights="write" pattern="{PAM}"/>
</policymap>
)";
  }
} // namespace luciole
