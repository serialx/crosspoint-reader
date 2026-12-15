#pragma once

#include <xp_ui_home.h>

#include <memory>
#include <string>

#include "activities/RustActivityAdapter.h"
#include "activities/reader/ReaderChromeListActivity.h"
#include "components/OptionPopup.h"

struct SleepListLeaf;
class RowCuts;

class FileBrowserActivity final : public RustActivityAdapter {
 public:
  // Books = standard reader browser; PickFirmware = filter to .bin only and return path via ActivityResult.
  enum class Mode { Books, PickFirmware };
#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
  static void finishNavigationLoading();
#endif

 private:
#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
  class Navigation;
  class NavigationRows;
  static bool withPresentationRows(void* owner, PresentationSource::Use use, void* context, DetachedRows* serial, bool);
  static bool describeLeaf(void*, const XpUiCommand&, SleepListLeaf&);
  static bool freezeResource(void*, ListBandPresentation&, const XpUiCommand&, XpUiRect);
#endif
  // File actions
  bool removeDirFile(const std::string& fullPath);
  void showEntryActions();
  void startRename();
  void renameSelectedFile(const std::string& oldPath, const std::string& oldEntry, const std::string& newStem,
                          const std::string& extension);
  void deleteSelected();

  Mode mode = Mode::Books;

  // Files state
  std::string basepath = "/";
  struct NameChunk {
    // Each entry, including its directory suffix and terminator, stays in one chunk.
    char names[1024];
    size_t used = 0;
    std::unique_ptr<NameChunk> next;
    ~NameChunk();
  };
  std::unique_ptr<NameChunk> names;
  std::unique_ptr<const char*[]> files;
  size_t fileCount = 0;
  void clearFiles();
  std::unique_ptr<char[]> fileNameBuffer;
  OptionPopup optionPopup;

  // Rust requests rows on demand. Only `files` scales with the directory;
  // label/value scratch buffers remain valid until the next row request.
  static constexpr size_t ROW_NAME_BUF_SIZE = 512;  // NAME_BUFFER_SIZE + "[]" + terminator slack
  char rowNameBuf[ROW_NAME_BUF_SIZE]{};
  char rowExtBuf[16]{};

  // CJK fallback glyphs are prewarmed for a bounded window of rows around the
  // viewport (one SD pass per list page, like the reader TOC) instead of the
  // whole folder. -1 = nothing prewarmed; reset by loadFiles().
  static constexpr int PREWARM_WINDOW = 24;
  int prewarmedStart = -1;
  void prewarmRowGlyphs(int start);

  int listCount() const;
  std::string_view entryName(size_t index) const;
  bool listEntry(const char* name, bool isDirectory) const;
  void activateSelected();
  XpUiFileState state{};
  Publication publication;
#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
  // A temporary reconstruction never accepts input or publishes hit rectangles.
  union {
    XpUiHomeListHits publishedHits{};
    const NavigationRows* navigationRows;
  };
#else
  XpUiHomeListHits publishedHits{};
#endif
  struct Frame {
    ReaderChromeCommands commands;
    XpUiFileState snapshot{};
    XpUiFileFeedback next{};
#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
    // Publishing copies hits to publishedHits before the completed frame records its header.
    union {
      XpUiHomeListHits hits{};
      ListBandPresentation::Receipt receipt;
    };
#else
    XpUiHomeListHits hits{};
#endif
  } frame;
  bool nativeLongPress = false, nativeLongTouch = false;
#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
  bool rebuilding = false;
#endif
  int nativeTouchX = 0, nativeTouchY = 0;
  uint8_t touchFeedback = 0;
  Publication* rustPublication() override { return &publication; }
  XpUiInterest rustInterest(uint32_t now) const override;
  XpUiEffect updateRust(const XpUiInput&) override;
  void applyRustEffect(const XpUiEffect&) override;
  bool buildRustScene(XpUiScene&) override;
  void rustPublished() override;
  void rustSceneFailed() override;
  void cancelRejectedInput(const XpUiInput&) override;
  MappedInputManager::Labels footerLabels() const;
  XpUiPaint rustResources() override;
  struct RowContext {
    FileBrowserActivity& owner;
    RowCuts* cuts;
  };
  XpUiHomeRows rows(RowContext& context);
  bool buildRows(XpUiScene& scene, RowCuts* cuts);
  XpUiFileFacts facts(int selected) const;
  const char* text(uint32_t handle);
  void loaded(uint8_t reason, int selected = 0);

  // Data loading
  void loadFiles();
  size_t findEntry(const std::string& name) const;

 public:
  explicit FileBrowserActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string initialPath = "/",
                               Mode mode = Mode::Books);
#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
  ~FileBrowserActivity() override { renderer.forgetPresentation(&frame.receipt.source); }
#endif
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&& lock) override;
};
