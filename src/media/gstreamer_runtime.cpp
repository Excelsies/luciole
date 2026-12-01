#include "media/gstreamer_runtime.h"

#include "i18n/i18n.h"
#include "media/bink2_demux.h"
#include "media/decoder_threads.h"

#include <cerrno>
#include <cstdint>
#include <format>
#include <sys/stat.h>

namespace {
  constexpr std::string_view kRegularOnlyKey = "media.gstreamer-runtime.only-regular-files-are-played";

  // Lowers every decoder whose class says it runs on a graphics device below automatic choice.
  void preferProcessorDecoders() {
    GList* decoders = gst_element_factory_list_get_elements(GST_ELEMENT_FACTORY_TYPE_DECODER, GST_RANK_NONE);
    for (GList* item = decoders; item != nullptr; item = item->next) {
      auto* factory = static_cast<GstElementFactory*>(item->data);
      const char* klass = gst_element_factory_get_metadata(factory, GST_ELEMENT_METADATA_KLASS);
      if (klass != nullptr && std::string_view(klass).contains("Hardware")) { // check-i18n:ignore-line
        gst_plugin_feature_set_rank(GST_PLUGIN_FEATURE(factory), GST_RANK_NONE);
      }
    }
    gst_plugin_feature_list_free(decoders);
  }

  // Demuxers that fetch their parts, and sources and parsers that open sockets. An RTP depayloader's class names
  // Network too, so a local file holding an RTP stream is refused as well.
  bool reachesNetwork(std::string_view klass) {
    // At most one pass per part of the class.
    while (!klass.empty()) {
      const auto slash = klass.find('/');
      const auto part = klass.substr(0, slash);
      if (part == "Network" || part == "Adaptive") { // check-i18n:ignore-line
        return true;
      }
      klass = slash == std::string_view::npos ? std::string_view{} : klass.substr(slash + 1);
    }
    return false;
  }

  // Ends `bin` with an error that says only local files are played.
  void postLocalOnly(GstBin* bin) {
    GError* error = g_error_new_literal(
        GST_RESOURCE_ERROR, GST_RESOURCE_ERROR_NOT_AUTHORIZED, i18n::tr(luciole::media::kLocalOnlyKey).c_str()
    );
    (void)gst_element_post_message(GST_ELEMENT(bin), gst_message_new_error(GST_OBJECT(bin), error, nullptr));
    g_error_free(error);
  }

  bool factoryReachesNetwork(GstElementFactory* factory) {
    const char* klass =
        factory != nullptr ? gst_element_factory_get_metadata(factory, GST_ELEMENT_METADATA_KLASS) : nullptr;
    return klass != nullptr && reachesNetwork(klass);
  }

  // The values of GstAutoplugSelectResult, which the plugin does not install a header for.
  constexpr gint kAutoplugTry = 0;
  constexpr gint kAutoplugSkip = 2;

  // A parser or decoder bin asks before it builds an element: one that would reach the network is never made, so
  // its streaming threads never start fetching.
  gint
  refuseFactory(GstElement* bin, GstPad* /*pad*/, GstCaps* /*caps*/, GstElementFactory* factory, gpointer /*data*/) {
    if (!factoryReachesNetwork(factory)) {
      return kAutoplugTry;
    }
    postLocalOnly(GST_BIN(bin));
    return kAutoplugSkip;
  }

  // The queue playsink puts before the video sink holds three pictures; two are enough, and a decoded picture is 12 MiB
  // at 4K.
  void limitVideoQueue(GstElement* element) {
    if (std::string_view(GST_OBJECT_NAME(element)) != "vqueue") {
      return;
    }
    GParamSpec* spec = g_object_class_find_property(G_OBJECT_GET_CLASS(element), "max-size-buffers");
    if (spec != nullptr && (spec->flags & G_PARAM_WRITABLE) != 0 && spec->value_type == G_TYPE_UINT) {
      g_object_set(element, "max-size-buffers", 2U, nullptr);
    }
  }

  // Refuses an element that would reach the network: it keeps its state and the bin ends with an error. A parser or
  // decoder bin is also told not to build one. A software video decoder is limited to the threads its stream needs.
  void refuseElement(GstBin* bin, GstBin* /*parent*/, GstElement* element, gpointer /*data*/) {
    luciole::media::limitDecoderThreads(element);
    limitVideoQueue(element);
    if (g_signal_lookup("autoplug-select", G_OBJECT_TYPE(element)) != 0) {
      g_signal_connect(element, "autoplug-select", G_CALLBACK(refuseFactory), nullptr);
    }
    if (!factoryReachesNetwork(gst_element_get_factory(element))) {
      return;
    }
    gst_element_set_locked_state(element, TRUE);
    postLocalOnly(bin);
  }

  // Whether the opened system output stands in a sink that plays nothing, as it does when no device opens.
  bool playsNothing(GstElement* sink) {
    if (!GST_IS_CHILD_PROXY(sink)) {
      return false;
    }
    const guint count = gst_child_proxy_get_children_count(GST_CHILD_PROXY(sink));
    for (guint i = 0; i < count; ++i) {
      GObject* child = gst_child_proxy_get_child_by_index(GST_CHILD_PROXY(sink), i);
      bool fake = false;
      if (child != nullptr && GST_IS_ELEMENT(child)) {
        GstElementFactory* factory = gst_element_get_factory(GST_ELEMENT(child));
        fake = factory != nullptr && std::string_view(GST_OBJECT_NAME(factory)).starts_with("fake");
      }
      if (child != nullptr) {
        g_object_unref(child);
      }
      if (fake) {
        return true;
      }
    }
    return false;
  }

  GstElement* silentSink() {
    GstElement* sink = gst_element_factory_make("fakesink", nullptr);
    if (sink != nullptr) {
      gst_object_ref_sink(sink);
      g_object_set(sink, "sync", TRUE, "enable-last-sample", FALSE, nullptr);
    }
    return sink;
  }
} // namespace

namespace {
  // Why GStreamer cannot start, kept as a cause and its detail: the sentence is made where it is shown, in the language
  // in use then, not where the first call happened.
  struct StartFailure {
    enum class Cause : std::uint8_t { None, CannotStart, BinkElements, MissingElement };
    Cause cause = Cause::None;
    std::string detail;
  };

  const StartFailure& startFailure() {
    // Never freed, so a pipeline built while the process exits still reads it.
    static const StartFailure* const failure = new StartFailure([] {
      using Cause = StartFailure::Cause;
      GError* error = nullptr;
      if (gst_init_check(nullptr, nullptr, &error) == FALSE) {
        StartFailure failed{Cause::CannotStart, error != nullptr ? error->message : ""};
        g_clear_error(&error);
        return failed;
      }
      if (!luciole::media::bink2::registerElements()) {
        return StartFailure{Cause::BinkElements, {}};
      }
      for (const char* name : {"playbin", "appsink", "videoconvertscale", "capsfilter", "fakesink", "identity"}) {
        GstElementFactory* factory = gst_element_factory_find(name);
        if (factory == nullptr) {
          return StartFailure{Cause::MissingElement, name};
        }
        gst_object_unref(factory);
      }
      preferProcessorDecoders();
      return StartFailure{};
    }());
    return *failure;
  }
} // namespace

std::string luciole::media::startProblem() {
  const auto& failure = startFailure();
  switch (failure.cause) {
  case StartFailure::Cause::CannotStart:
    return i18n::tr("media.gstreamer-runtime.gstreamer-cannot-start-reason", "reason", failure.detail);
  case StartFailure::Cause::BinkElements:
    return i18n::tr("media.bink2-demux.gstreamer-did-not-take-the-elements");
  case StartFailure::Cause::MissingElement:
    return i18n::tr("media.gstreamer-runtime.gstreamer-has-no-element", "name", failure.detail);
  case StartFailure::Cause::None:
    break;
  }
  return {};
}

std::string luciole::media::fileProblem(const std::string& path) {
  struct stat status{};
  if (::stat(path.c_str(), &status) != 0) {
    return i18n::tr("media.gstreamer-runtime.the-file-cannot-be-read-reason", "reason", g_strerror(errno));
  }
  return S_ISREG(status.st_mode) ? std::string{} : i18n::tr(kRegularOnlyKey);
}

void luciole::media::refuseNetwork(GstElement* bin) {
  g_signal_connect(bin, "deep-element-added", G_CALLBACK(refuseElement), nullptr);
}

luciole::media::AudioSink luciole::media::openAudioSink(AudioOutput output) {
  if (output == AudioOutput::Silent) {
    return {.element = silentSink(), .deviceMissing = false};
  }
  GstElement* system = gst_element_factory_make("autoaudiosink", nullptr);
  if (system != nullptr) {
    gst_object_ref_sink(system);
    if (gst_element_set_state(system, GST_STATE_READY) == GST_STATE_CHANGE_SUCCESS && !playsNothing(system)) {
      return {.element = system, .deviceMissing = false};
    }
    (void)gst_element_set_state(system, GST_STATE_NULL);
    gst_object_unref(system);
  }
  return {.element = silentSink(), .deviceMissing = true};
}
