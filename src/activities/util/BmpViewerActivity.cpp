#include "BmpViewerActivity.h"

#include <Bitmap.h>
#include <Epub/converters/JpegToFramebufferConverter.h>
#include <Epub/converters/PngToFramebufferConverter.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Memory.h>

#include <algorithm>

#include "CrossPointSettings.h"
#include "ViewerImagePresentation.h"
#include "activities/util/ConfirmationActivity.h"
#include "components/ReaderActionPresentation.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace {
constexpr char CUSTOM_SLEEP_ROOT_BMP[] = "/sleep.bmp";
constexpr char CUSTOM_SLEEP_TMP_BMP[] = "/sleep.bmp.tmp";
constexpr char JPEG_SLEEP_TMP_PXC[] = "/sleep.bmp.pxc.tmp";
constexpr char TRANSPARENT_SLEEP_ROOT_BMP[] = "/sleep-overlay.bmp";
constexpr char TRANSPARENT_SLEEP_ROOT_PNG[] = "/sleep-overlay.png";
constexpr size_t COPY_BUFFER_SIZE = 2048;
constexpr uint8_t GRAYSCALE_PALETTE[] = {0, 0, 0, 0, 85, 85, 85, 0, 170, 170, 170, 0, 255, 255, 255, 0};

RenderConfig fitImage(const ImageDimensions& dimensions, const GfxRenderer& renderer) {
  const float scale = std::min({static_cast<float>(renderer.getScreenWidth()) / dimensions.width,
                                static_cast<float>(renderer.getScreenHeight()) / dimensions.height, 1.0f});
  const int width = std::max(1, std::min(renderer.getScreenWidth(), static_cast<int>(dimensions.width * scale)));
  const int height = std::max(1, std::min(renderer.getScreenHeight(), static_cast<int>(dimensions.height * scale)));
  RenderConfig config{(renderer.getScreenWidth() - width) / 2, (renderer.getScreenHeight() - height) / 2, width,
                      height};
  config.useExactDimensions = true;
  return config;
}

bool overlaySleepMode() {
  const uint8_t mode = SETTINGS.sleepScreen;
  return mode == CrossPointSettings::SLEEP_SCREEN_MODE::TRANSPARENT_CUSTOM ||
         mode == CrossPointSettings::SLEEP_SCREEN_MODE::COVER_TRANSPARENT;
}
}  // namespace

BmpViewerActivity::BmpViewerActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string path)
    : BootUiActivity("BmpViewer", renderer, mappedInput), filePath(std::move(path)) {}

void BmpViewerActivity::loadSiblingImages() {
  siblingImages.clear();
  state.selected = -1;

  if (filePath.empty()) return;

  std::string dirPath = FsHelpers::extractFolderPath(filePath);
  size_t lastSlash = filePath.find_last_of('/');
  std::string fileName = (lastSlash != std::string::npos) ? filePath.substr(lastSlash + 1) : filePath;

  auto dir = Storage.open(dirPath.c_str());
  if (!dir || !dir.isDirectory()) {
    if (dir) dir.close();
    return;
  }

  const auto name = makeUniqueNoThrow<char[]>(500);
  if (!name) {
    LOG_ERR("BMP", "OOM: sibling filename buffer");
    return;
  }
  size_t imageCount = 0;
  for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
    if (file.isDirectory()) continue;
    file.getName(name.get(), 500);
    if (name[0] != '.' && FsHelpers::hasImageExtension(std::string_view{name.get()})) ++imageCount;
  }
  dir.rewindDirectory();
  siblingImages.reserve(imageCount);

  for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
    if (!file.isDirectory()) {
      file.getName(name.get(), 500);
      if (name[0] != '.') {
        std::string fname(name.get());
        if (FsHelpers::hasImageExtension(fname)) {
          siblingImages.push_back(fname);
        }
      }
    }
    file.close();
  }
  dir.close();

  FsHelpers::sortFileList(siblingImages);

  const auto image = std::find(siblingImages.begin(), siblingImages.end(), fileName);
  if (image != siblingImages.end()) {
    state.selected = static_cast<int>(image - siblingImages.begin());
  }
}

bool BmpViewerActivity::canSetSleepCover() const {
  return FsHelpers::hasBmpExtension(filePath) || FsHelpers::hasJpgExtension(filePath) ||
         (overlaySleepMode() && FsHelpers::hasPngExtension(filePath));
}

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
namespace {
struct WhitePage {
  std::unique_ptr<uint8_t[]> band;
  static bool prepare(void* raw) {
    auto& page = *static_cast<WhitePage*>(raw);
    if (page.band) return true;
    constexpr size_t bytes = DetachedRows::stride * DetachedRows::bandHeight;
    page.band = makeUniqueNoThrow<uint8_t[]>(bytes);
    if (page.band) memset(page.band.get(), 255, bytes);
    return page.band != nullptr;
  }
};

bool replayWhite(void*, PresentationSource::Use use, void* context, DetachedRows* detached, bool) {
  if (detached) {
    auto page = makeUniqueNoThrow<WhitePage>();
    if (!page) return false;
    static constexpr DetachedRows::Operations ops{
        [](void* raw, int, int) -> const uint8_t* { return static_cast<WhitePage*>(raw)->band.get(); },
        [](void* raw) { delete static_cast<WhitePage*>(raw); }, WhitePage::prepare,
        [](void* raw) { static_cast<WhitePage*>(raw)->band.reset(); }};
    detached->adopt(page.release(), ops);
    return true;
  }
  PresentationRows rows{nullptr, [](void*, uint8_t* dst, int, int count) {
                          memset(dst, 255, DetachedRows::stride * count);
                          return true;
                        }};
  use(context, rows);
  return true;
}

[[gnu::noinline]] bool showBlank(GfxRenderer& renderer) {
  if (display.isInverted()) return false;
  ResidentImageFrame frame(
      renderer,
      [](void*, const XpGlyphTarget& band, uint8_t) {
        memset(band.buffer, 255, band.bufferLen);
        return true;
      },
      nullptr);
  if (!frame.install()) {
    LOG_DBG("BMP", "Band refusal: source-install (exit)");
    return false;
  }
  renderer.displayBuffer(HalDisplay::HALF_REFRESH);
  static constexpr PresentationSource white{nullptr, replayWhite};
  renderer.publishPresentation(&white);
  return true;
}
}  // namespace
struct ViewerUnderlay {
  BmpViewerActivity& activity;
  GfxRenderer& renderer;
  const std::string& path;
  uint8_t hints;
  ListBandPresentation::Receipt receipt{{this, replay}, {}, 0, 0};
  bool active = true;

  std::unique_ptr<ViewerImagePresentation> bitmap() {
    HalFile file;
    if (!Storage.openFileForRead("BMP", path, file)) return {};
    Bitmap source(file, true);
    if (source.parseHeaders() != BmpReaderError::Ok) return {};
    const auto position = xp_ui_image_place(source.getWidth(), source.getHeight(), renderer.getScreenWidth(),
                                            renderer.getScreenHeight(), false);
    auto page = makeUniqueNoThrow<ViewerImagePresentation>(renderer, position.x, position.y, source.getWidth(),
                                                           source.getHeight(), source.hasGreyscale());
    if (!page || !page->allocate() || !page->readBitmap(source)) return {};
    return page;
  }
  std::unique_ptr<ViewerImagePresentation> image() {
    if (FsHelpers::hasBmpExtension(path)) return bitmap();
    const bool jpeg = FsHelpers::hasJpgExtension(path);
    if (!jpeg && !FsHelpers::hasPngExtension(path)) return {};
    JpegToFramebufferConverter jpg;
    PngToFramebufferConverter png;
    auto& decoder = jpeg ? static_cast<ImageToFramebufferDecoder&>(jpg) : static_cast<ImageToFramebufferDecoder&>(png);
    ImageDimensions dims{};
    if (!decoder.getDimensions(path, dims) || dims.width <= 0 || dims.height <= 0) return {};
    auto config = fitImage(dims, renderer);
    auto page = makeUniqueNoThrow<ViewerImagePresentation>(renderer, config.x, config.y, config.maxWidth,
                                                           config.maxHeight, jpeg);
    if (!page || !page->allocate()) return {};
    config.resident = &page->output;
    if (!decoder.decodeToFramebuffer(path, renderer, config) || !page->complete) return {};
    return page;
  }
  static bool replay(void* owner, PresentationSource::Use use, void* context, DetachedRows* detached, bool) {
    auto& self = *static_cast<ViewerUnderlay*>(owner);
    auto page = self.image();
    if (page ? !page->captureHints(self.activity, self.hints, true) : Storage.exists(self.path.c_str())) return false;
    auto frame = makeUniqueNoThrow<ListBandPresentation>(self.renderer, XpUiScene{});
    if (!frame) return false;
    frame->replay(self.receipt, false);
    if (page) {
      if (!frame->prepareRaster(ViewerImagePresentation::paintLogical, page.release(),
                                [](void* p) { delete static_cast<ViewerImagePresentation*>(p); }))
        return false;
    } else if (!frame->prepareRaster(
                   [](void*, const XpGlyphTarget& band) {
                     memset(band.buffer, 255, band.bufferLen);
                     return true;
                   },
                   nullptr, nullptr)) {
      return false;
    }
    return ListBandPresentation::deliver(std::move(frame), use, context, detached);
  }
  bool submit(const char* message, const Rect& box, int progress) {
    if (active) active = BaseTheme::drawPopupFrom(renderer, receipt.source, message, box, progress);
    return active;
  }
};

struct ViewerReceipt {
  ReaderActionLabels actions{};
  uint32_t generation = 0;
};

namespace {
class BandViewer final : public BmpViewerActivity {
  ViewerReceipt receipt;
  ViewerReceipt* displayedImage() override { return &receipt; }

 public:
  using BmpViewerActivity::BmpViewerActivity;
  ~BandViewer() override { renderer.forgetDirectPresentation(this); }
};

// The command owns these pixels. Detached painting uses only its captured geometry and masks.
struct ViewerRows {
  std::unique_ptr<ViewerImagePresentation> image;
  XpGlyphTarget target;
  std::unique_ptr<uint8_t[]> scratch;
  static bool paint(void* raw, uint8_t* dest, int first, int count) {
    auto& self = *static_cast<ViewerRows*>(raw);
    auto t = self.target;
    t.buffer = dest;
    t.bufferLen = count * DetachedRows::stride;
    t.originY = first;
    t.rows = count;
    return ViewerImagePresentation::paintLogical(self.image.get(), t);
  }
};
}  // namespace

std::unique_ptr<BmpViewerActivity> BmpViewerActivity::create(GfxRenderer& renderer, MappedInputManager& input,
                                                             std::string path) {
  if (display.getController() == HalDisplay::Controller::UC8253) {
    if (auto viewer = makeUniqueNoThrow<BandViewer>(renderer, input, std::move(path))) return viewer;
  }
  return makeUniqueNoThrow<BmpViewerActivity>(renderer, input, std::move(path));
}

bool BmpViewerActivity::replayImage(void* raw, PresentationSource::Use use, void* context, DetachedRows* detached,
                                    bool repeat) {
  auto& self = *static_cast<BmpViewerActivity*>(raw);
  if (!self.committedImage) return false;
  auto remember = [](void* raw, const ReaderActionLabels& labels) {
    static_cast<BmpViewerActivity*>(raw)->displayedImage()->actions = labels;
    return true;
  };
  return ReaderActionPresentation::replay(self.renderer, {raw, replayImage}, replayBareImage,
                                          self.displayedImage()->actions, remember, use, context, detached, repeat);
}

bool BmpViewerActivity::replayBareImage(void* raw, PresentationSource::Use use, void* context, DetachedRows* detached,
                                        bool) {
  auto& self = *static_cast<BmpViewerActivity*>(raw);
  ViewerUnderlay view{self, self.renderer, self.filePath, self.committedHints};
  auto image = view.image();
  if (!image || image->imageGeneration() != self.displayedImage()->generation ||
      !image->captureHints(self, self.committedHints, true))
    return false;
  XpPageTarget target{};
  self.renderer.pageTarget(target, false);
  target.glyphs.buffer = nullptr;
  target.glyphs.strip = 1;
  ViewerRows page{std::move(image), target.glyphs, {}};
  if (!detached) {
    PresentationRows source{&page, ViewerRows::paint};
    use(context, source);
    return true;
  }
  auto saved = makeUniqueNoThrow<ViewerRows>(std::move(page));
  if (!saved) return false;
  saved->scratch = makeUniqueNoThrow<uint8_t[]>(DetachedRows::bandHeight * DetachedRows::stride);
  if (!saved->scratch) return false;
  static constexpr DetachedRows::Operations ops{
      [](void* p, int first, int count) -> const uint8_t* {
        auto& rows = *static_cast<ViewerRows*>(p);
        return ViewerRows::paint(p, rows.scratch.get(), first, count) ? rows.scratch.get() : nullptr;
      },
      [](void* p) { delete static_cast<ViewerRows*>(p); }};
  detached->adopt(saved.release(), ops);
  return true;
}

bool BmpViewerActivity::presentImage(ViewerImagePresentation& page) {
  const auto hints = xp_ui_image_hints(&state);
  if (!page.captureHints(*this, hints) || !page.show()) return false;
  committedHints = hints;
  committedImage = true;
  if (auto* receipt = displayedImage()) {
    *receipt = {{}, page.imageGeneration()};
    renderer.publishPresentation(this, replayImage);
  }
  return true;
}

[[gnu::noinline]] bool BmpViewerActivity::renderResidentFile(ImageToFramebufferDecoder& decoder,
                                                             const RenderConfig& fit, bool gray) {
  auto page = makeUniqueNoThrow<ViewerImagePresentation>(renderer, fit.x, fit.y, fit.maxWidth, fit.maxHeight, gray);
  if (!page || !page->allocate()) return false;
  auto config = fit;
  config.resident = &page->output;
  return decoder.decodeToFramebuffer(filePath, renderer, config) && page->complete && presentImage(*page);
}

[[gnu::noinline]] bool BmpViewerActivity::renderResidentBitmap(const Bitmap& source, int x, int y) {
  auto page = makeUniqueNoThrow<ViewerImagePresentation>(renderer, x, y, source.getWidth(), source.getHeight(),
                                                         source.hasGreyscale());
  if (!page || !page->allocate()) return false;
  // Use a separate cursor so refusal leaves the buffered decoder at its original first row.
  {
    HalFile input;
    if (!Storage.openFileForRead("BMP", filePath, input)) return false;
    Bitmap pixels(input, true);
    if (pixels.parseHeaders() != BmpReaderError::Ok || pixels.getWidth() != source.getWidth() ||
        pixels.getHeight() != source.getHeight() || pixels.getBpp() != source.getBpp() || !page->readBitmap(pixels))
      return false;
  }
  return presentImage(*page);
}
#endif

bool BmpViewerActivity::renderImage() {
  const bool jpeg = FsHelpers::hasJpgExtension(filePath);
  JpegToFramebufferConverter jpegDecoder;
  PngToFramebufferConverter pngDecoder;
  ImageToFramebufferDecoder& decoder =
      jpeg ? static_cast<ImageToFramebufferDecoder&>(jpegDecoder) : static_cast<ImageToFramebufferDecoder&>(pngDecoder);
  ImageDimensions dimensions;
  if (!decoder.getDimensions(filePath, dimensions)) return false;
  if (dimensions.width <= 0 || dimensions.height <= 0) return false;

  const auto config = fitImage(dimensions, renderer);
#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
  if (display.getController() == HalDisplay::Controller::UC8253 && renderResidentFile(decoder, config, jpeg))
    return true;
#endif
  const auto drawImage = [&]() {
    if (!decoder.decodeToFramebuffer(filePath, renderer, config)) return false;
    return paintBootView(XP_UI_BOOT_IMAGE_HINTS, XP_UI_NONE);
  };

  if (!drawImage()) return false;
  if (!jpeg) {
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return true;
  }

  const bool absolute = renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Absolute).supported();
  if (absolute && !renderer.displayGrayscaleBase(HalDisplay::GrayscaleMode::Absolute)) return false;
  if (!absolute) renderer.displayGrayscaleBase(HalDisplay::HALF_REFRESH);
  bool ready = true;
  // ponytail: decode each plane; add a pixel cache if large-image latency needs it.
  for (const auto mode : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
    renderer.clearScreen(absolute ? 0xFF : 0x00);
    renderer.setRenderMode(mode);
    if (!drawImage()) {
      ready = false;
      break;
    }
    if (mode == GfxRenderer::GRAYSCALE_LSB) {
      renderer.copyGrayscaleLsbBuffers();
    } else {
      renderer.copyGrayscaleMsbBuffers();
    }
  }
  if (ready) renderer.displayGrayBuffer();

  renderer.setRenderMode(GfxRenderer::BW);
  renderer.clearScreen();
  if (!drawImage()) ready = false;
  renderer.cleanupGrayscaleWithFrameBuffer();
  return ready;
}

void BmpViewerActivity::onEnter() { enterImage(nullptr); }

void BmpViewerActivity::enterImage(ViewerUnderlay* outgoing) {
  Activity::onEnter();

  if (siblingImages.empty() && !filePath.empty()) {
    loadSiblingImages();
  }

  state.count = siblingImages.size();
  state.can_set_cover = canSetSleepCover();
  paintImageView(outgoing);
}

void BmpViewerActivity::paintImageView(ViewerUnderlay* outgoing) {
  ViewPublication publication(*this);
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();
  const char* loading = tr(STR_LOADING_POPUP);
  Rect popupRect;
#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
  committedImage = false;
  if (outgoing) popupRect = BaseTheme::popupBounds(renderer, loading);
  if (!outgoing || !outgoing->submit(loading, popupRect, 0))
#endif
    popupRect = GUI.drawPopup(renderer, loading);
  const auto progress = [&](int percentage) {
#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
    if (outgoing && outgoing->submit(nullptr, popupRect, percentage)) return;
#endif
    GUI.fillPopupProgress(renderer, popupRect, percentage);
  };
  progress(20);
  if (FsHelpers::hasPngExtension(filePath) || FsHelpers::hasJpgExtension(filePath)) {
    renderer.clearScreen();
    if (!renderImage()) {
      paintBootView(XP_UI_BOOT_IMAGE_ERROR, XP_UI_HALF, ViewData{nullptr, tr(STR_FILE_OPEN_FAILED)},
                    XP_UI_BOOT_ONLY_FIRST_HINT);
    }
    return;
  }

  HalFile file;
  // 1. Open the BMP file
  if (Storage.openFileForRead("BMP", filePath, file)) {
    Bitmap bitmap(file, true,
                  renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Absolute).supported() &&
                      display.getController() == HalDisplay::Controller::SSD1677);

    // 2. Parse headers to get dimensions
    if (bitmap.parseHeaders() == BmpReaderError::Ok) {
      const auto placement = xp_ui_image_place(bitmap.getWidth(), bitmap.getHeight(), pageWidth, pageHeight, false);
      const int x = placement.x, y = placement.y;

      progress(50);

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
      if (display.getController() == HalDisplay::Controller::UC8253 && renderResidentBitmap(bitmap, x, y)) return;
#endif
      renderer.clearScreen();
      if (!renderer.drawBitmap(bitmap, x, y, pageWidth, pageHeight, 0, 0)) {
        paintBootView(XP_UI_BOOT_IMAGE_ERROR, XP_UI_HALF, ViewData{nullptr, tr(STR_FILE_OPEN_FAILED)},
                      XP_UI_BOOT_NO_HINTS);
        return;
      }

      // Draw UI hints on the base layer
      paintBootView(XP_UI_BOOT_IMAGE_HINTS, XP_UI_NONE);
      if (bitmap.hasGreyscale()) {
        const bool absolute = renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Absolute).supported();
        if (absolute && !renderer.displayGrayscaleBase(HalDisplay::GrayscaleMode::Absolute)) return;
        if (!absolute) renderer.displayGrayscaleBase(HalDisplay::HALF_REFRESH);
        bool planesReady = true;
        for (const auto mode : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
          if (bitmap.rewindToData() != BmpReaderError::Ok) {
            LOG_ERR("BMP", "Failed to rewind bitmap for grayscale rendering");
            planesReady = false;
            break;
          }
          renderer.clearScreen(absolute ? 0xFF : 0x00);
          renderer.setRenderMode(mode);
          if (!renderer.drawBitmap(bitmap, x, y, pageWidth, pageHeight, 0, 0)) {
            planesReady = false;
            break;
          }
          paintBootView(XP_UI_BOOT_IMAGE_HINTS, XP_UI_NONE);
          if (mode == GfxRenderer::GRAYSCALE_LSB) {
            renderer.copyGrayscaleLsbBuffers();
          } else {
            renderer.copyGrayscaleMsbBuffers();
          }
        }
        if (planesReady) renderer.displayGrayBuffer();

        // Rebuild the BW framebuffer for popups and subsequent differential updates.
        renderer.setRenderMode(GfxRenderer::BW);
        renderer.clearScreen();
        if (bitmap.rewindToData() != BmpReaderError::Ok ||
            !renderer.drawBitmap(bitmap, x, y, pageWidth, pageHeight, 0, 0)) {
          LOG_ERR("BMP", "Failed to rewind bitmap to restore the BW framebuffer");
          paintBootView(XP_UI_BOOT_IMAGE_ERROR, XP_UI_NONE, ViewData{nullptr, tr(STR_FILE_OPEN_FAILED)},
                        XP_UI_BOOT_NO_HINTS | XP_UI_BOOT_RETAIN);
          planesReady = false;
        }
        paintBootView(XP_UI_BOOT_IMAGE_HINTS, XP_UI_NONE);
        renderer.cleanupGrayscaleWithFrameBuffer();
        if (!planesReady) renderer.displayBuffer(HalDisplay::HALF_REFRESH);
      } else {
        renderer.displayBuffer(HalDisplay::FAST_REFRESH);
      }

    } else {
      // Handle file parsing error
      paintBootView(XP_UI_BOOT_IMAGE_ERROR, XP_UI_HALF, ViewData{nullptr, tr(STR_INVALID_BMP_FILE)});
    }

    file.close();
  } else {
    // Handle file open error
    paintBootView(XP_UI_BOOT_IMAGE_ERROR, XP_UI_HALF, ViewData{nullptr, tr(STR_FILE_OPEN_FAILED)});
  }
}

void BmpViewerActivity::onExit() {
  Activity::onExit();
#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
  if (display.getController() == HalDisplay::Controller::UC8253 && showBlank(renderer)) return;
#endif
  renderer.clearScreen();
  renderer.displayBuffer(HalDisplay::HALF_REFRESH);
}

bool BmpViewerActivity::saveJpegSleepCover() {
  if (Storage.exists(JPEG_SLEEP_TMP_PXC) && !Storage.remove(JPEG_SLEEP_TMP_PXC)) {
    LOG_ERR("BMP", "Failed to remove previous sleep image pixels");
    return false;
  }
  bool keepBmpTemp = false;
  const ScopedCleanup cleanup{[&keepBmpTemp]() {
    Storage.remove(JPEG_SLEEP_TMP_PXC);
    if (!keepBmpTemp) Storage.remove(CUSTOM_SLEEP_TMP_BMP);
  }};

  JpegToFramebufferConverter decoder;
  ImageDimensions dimensions;
  if (!decoder.getDimensions(filePath, dimensions)) return false;
  auto config = fitImage(dimensions, renderer);
  if (SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP &&
      (dimensions.width > renderer.getScreenWidth() || dimensions.height > renderer.getScreenHeight())) {
    const float ratio = static_cast<float>(dimensions.width) / dimensions.height;
    const float screenRatio = static_cast<float>(renderer.getScreenWidth()) / renderer.getScreenHeight();
    config.x = config.y = 0;
    config.maxWidth = renderer.getScreenWidth();
    config.maxHeight = renderer.getScreenHeight();
    if (ratio > screenRatio) {
      config.sourceCropX = 1.0f - screenRatio / ratio;
    } else {
      config.sourceCropY = 1.0f - ratio / screenRatio;
    }
  }
  config.cachePath = JPEG_SLEEP_TMP_PXC;
  renderer.clearScreen();
  bool cacheWritten;
  if (!decoder.decodeToFramebuffer(filePath, renderer, config, cacheWritten) || !cacheWritten) {
    LOG_ERR("BMP", "Failed to decode sleep image pixels");
    return false;
  }

  HalFile input, output;
  if (!Storage.openFileForRead("BMP", JPEG_SLEEP_TMP_PXC, input)) return false;
  uint16_t width, height;
  if (input.read(&width, sizeof(width)) != sizeof(width) || input.read(&height, sizeof(height)) != sizeof(height) ||
      width != config.maxWidth || height != config.maxHeight) {
    LOG_ERR("BMP", "Invalid sleep image pixels");
    return false;
  }
  const size_t pixelRowBytes = (width + 3) / 4;
  const size_t bmpRowBytes = (width + 15) / 16 * 4;
  if (input.size() != 4 + pixelRowBytes * height) {
    LOG_ERR("BMP", "Incomplete sleep image pixels");
    return false;
  }
  auto row = makeUniqueNoThrow<uint8_t[]>(bmpRowBytes);
  if (!row) {
    LOG_ERR("BMP", "OOM: sleep image row");
    return false;
  }
  if (!Storage.openFileForWrite("BMP", CUSTOM_SLEEP_TMP_BMP, output)) return false;
  BmpHeader header;
  createBmpHeader(&header, width, height, BmpRowOrder::TopDown);
  header.infoHeader.biBitCount = 2;
  header.infoHeader.biClrUsed = header.infoHeader.biClrImportant = 4;
  header.infoHeader.biSizeImage = bmpRowBytes * height;
  header.fileHeader.bfOffBits = sizeof(header) - sizeof(header.colors) + sizeof(GRAYSCALE_PALETTE);
  header.fileHeader.bfSize = header.fileHeader.bfOffBits + header.infoHeader.biSizeImage;
  if (output.write(&header, sizeof(header) - sizeof(header.colors)) != sizeof(header) - sizeof(header.colors) ||
      output.write(GRAYSCALE_PALETTE, sizeof(GRAYSCALE_PALETTE)) != sizeof(GRAYSCALE_PALETTE)) {
    LOG_ERR("BMP", "Failed to write sleep image header");
    return false;
  }
  for (int y = 0; y < height; ++y) {
    if (input.read(row.get(), pixelRowBytes) != pixelRowBytes || output.write(row.get(), bmpRowBytes) != bmpRowBytes) {
      LOG_ERR("BMP", "Failed to write sleep image row %d", y);
      return false;
    }
  }
  if (!output.close()) {
    LOG_ERR("BMP", "Failed to close sleep image");
    return false;
  }
  if (!Storage.replaceFile(CUSTOM_SLEEP_TMP_BMP, CUSTOM_SLEEP_ROOT_BMP)) {
    // ponytail: FAT replacement is not atomic; keep the complete temp for recovery.
    keepBmpTemp = true;
    LOG_ERR("BMP", "Failed to publish sleep image");
    return false;
  }
  return true;
}

void BmpViewerActivity::doSetSleepCover() {
  GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));

  const bool jpeg = FsHelpers::hasJpgExtension(filePath);
  const bool transparentMode = !jpeg && overlaySleepMode();
  if (!canSetSleepCover()) return;

  const char* destination =
      transparentMode ? (FsHelpers::hasPngExtension(filePath) ? TRANSPARENT_SLEEP_ROOT_PNG : TRANSPARENT_SLEEP_ROOT_BMP)
                      : CUSTOM_SLEEP_ROOT_BMP;
  bool success = filePath == destination;

  if (jpeg) {
    success = saveJpegSleepCover();
  } else if (!success) {
    auto buffer = makeUniqueNoThrow<uint8_t[]>(COPY_BUFFER_SIZE);
    if (!buffer) {
      LOG_ERR("BMP", "OOM: sleep cover copy buffer");
    } else {
      // Copy beside the target and swap in only a complete image, so a failed
      // copy keeps the previous sleep cover instead of a truncated one.
      const std::string tmp = std::string(destination) + ".tmp";
      HalFile inFile, outFile;
      if (Storage.openFileForRead("BMP", filePath, inFile) && Storage.openFileForWrite("BMP", tmp, outFile)) {
        int bytesRead;
        success = true;
        while ((bytesRead = inFile.read(buffer.get(), COPY_BUFFER_SIZE)) > 0) {
          if (outFile.write(buffer.get(), static_cast<size_t>(bytesRead)) != static_cast<size_t>(bytesRead)) {
            success = false;
            break;
          }
        }
        if (bytesRead < 0) success = false;
        outFile.close();
        success = success && Storage.replaceFile(tmp.c_str(), destination);
        if (!success) Storage.remove(tmp.c_str());
      }
    }
  }

  if (success) {
    if (!transparentMode) SETTINGS.sleepScreen = CrossPointSettings::SLEEP_SCREEN_MODE::CUSTOM;
    SETTINGS.saveToFile();
    GUI.drawPopup(renderer, tr(STR_DONE));
  } else {
    GUI.drawPopup(renderer, tr(STR_FAILED_LOWER));
  }

  delay(1000);
  onEnter();
}

void BmpViewerActivity::loop() {
  if (consumeRejectedInput()) return;
  int x, y;
  longPress = mappedInput.wasScreenLongPress(x, y);
  RustActivityAdapter::loop();
}

XpUiInterest BmpViewerActivity::rustInterest(uint32_t now) const {
  auto interest = xp_ui_boot_interest(false);
  if (longPress) {
    interest.deadline_enabled = 1;
    interest.deadline_ms = now;
  }
  return interest;
}

XpUiEffect BmpViewerActivity::updateRust(const XpUiInput& input) {
  auto event = input;
  if (longPress) event.action = 1;
  return xp_ui_image_update(&state, &event);
}

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
[[gnu::noinline]] void BmpViewerActivity::selectSibling(const std::string& directory, int index) {
  auto previous = std::move(filePath);
  filePath = directory + siblingImages[index];
  ViewerUnderlay outgoing{*this, renderer, previous, committedHints};
  enterImage(&outgoing);
}
#endif

void BmpViewerActivity::applyRustEffect(const XpUiEffect& effect) {
  switch (static_cast<XpUiEffectKind>(effect.kind)) {
    case XP_UI_EFFECT_NONE:
      return;
    case XP_UI_CANCEL:
      activityManager.goToFileBrowser(filePath);
      return;
    case XP_UI_SCROLL: {
      std::string dirPath = FsHelpers::extractFolderPath(filePath);
      if (dirPath.back() != '/') dirPath += "/";
#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
      if (committedImage && display.getController() == HalDisplay::Controller::UC8253)
        return selectSibling(dirPath, effect.value);
#endif
      filePath = dirPath + siblingImages[effect.value];
      onEnter();
      return;
    }
    case XP_UI_ACTIVATE: {
      auto confirmation = makeUniqueNoThrow<ConfirmationActivity>(
          renderer, mappedInput, tr(STR_SET_SLEEP_COVER_CONFIRM), filePath.substr(filePath.find_last_of('/') + 1));
      if (!confirmation) {
        LOG_ERR("BMP", "OOM: sleep cover confirmation (%zu bytes)", sizeof(ConfirmationActivity));
        return;
      }
      startActivityForResult(std::move(confirmation), [this](const ActivityResult& result) {
        if (result.isCancelled) {
          onEnter();
          return;
        }
        doSetSleepCover();
      });
      return;
    }
  }
}

void BmpViewerActivity::drawBootHints() { drawImageHints(xp_ui_image_hints(&state)); }

void BmpViewerActivity::drawImageHints(const uint8_t flags) {
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), flags & 1 ? tr(STR_SET_SLEEP_COVER) : "",
                                            flags & 2 ? "<" : "", flags & 4 ? ">" : "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}
