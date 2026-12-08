#include "MenuPresentation.h"

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
#include <I18n.h>
#include <Memory.h>
#include <xp_settings_shell.h>

#include "SleepListSource.h"
#include "activities/OwnedLegacyActivity.h"
#include "activities/network/NetworkModeSelectionActivity.h"

extern GfxRenderer renderer;
extern MappedInputManager mappedInputManager;

namespace {
struct SettingsCommandTail {
  XpUiCommand* spare;
  size_t count;
  const char* labels[6];
};

struct NetworkCommandTail {
  XpUiCommand* spare;
  size_t count;
  void* object;
};

struct MenuPresentation {
  ListBandPresentation::Receipt receipt;
  const XpUiCommand* commands;
  NetworkModeSelectionActivity* network;
  const char* labels[6];

  static bool describe(void* p, const XpUiCommand& command, SleepListLeaf& leaf) {
    auto& root = *static_cast<MenuPresentation*>(p);
    const auto handle = command.resource;
    if (handle == (root.network ? XP_UI_NETWORK_HEADER : 0x80000001u)) {
      leaf.kind = SleepListLeaf::Kind::Custom;
      leaf.labels[0] = root.network ? tr(STR_FILE_TRANSFER) : tr(STR_SETTINGS_TITLE);
      leaf.labels[1] = root.network ? nullptr : CROSSPOINT_VERSION;
      leaf.custom = [](GfxRenderer&, ListBandPresentation& frame, const XpUiCommand& c, XpUiRect clip,
                       const SleepListLeaf& header) {
        return frame.screenHeader(c, clip, header.labels[0], header.labels[1], true);
      };
      return true;
    }
    if (handle == (root.network ? XP_UI_NETWORK_FOOTER : 0x80000002u)) {
      leaf.kind = SleepListLeaf::Kind::Footer;
      const auto labels = mappedInputManager.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
      leaf.labels[0] = labels.btn1;
      leaf.labels[1] = labels.btn2;
      leaf.labels[2] = labels.btn3;
      leaf.labels[3] = labels.btn4;
      return true;
    }
    if (root.network) return root.network->describeSleepRow(command, leaf);
    if (handle == 0 || handle > 24) return false;
    const unsigned row = (handle - 1) / 4;
    if ((handle - 1) % 4 == 0) {
      leaf.labels[0] = root.labels[row];
      return true;
    }
    if (handle % 4 != 0) return false;
    leaf.kind = SleepListLeaf::Kind::Custom;
    leaf.iconId = row + 1;
    leaf.custom = [](GfxRenderer&, ListBandPresentation& frame, const XpUiCommand& c, XpUiRect clip,
                     const SleepListLeaf& icon) {
      return frame.stamp(
          ListBandPresentation::Ink::Both,
          [](void* p, const XpGlyphTarget*, const XpUiCommand* c, XpUiRect bounds) {
            xp_settings_shell_paint(c, bounds, "", static_cast<const SleepListLeaf*>(p)->iconId);
          },
          const_cast<SleepListLeaf*>(&icon), c, clip);
    };
    return true;
  }

  static bool replay(void* p, PresentationSource::Use use, void* context, DetachedRows* detached, bool repeat) {
    auto& root = *static_cast<MenuPresentation*>(p);
    if (detached && repeat &&
        captureSleepList(renderer, root.commands, root.receipt.commands, root.receipt, p, describe, *detached))
      return true;
    const XpUiScene scene{root.commands, nullptr, nullptr, 1, root.receipt.commands, 0, 0, XP_UI_NONE, 0};
    auto frame = makeUniqueNoThrow<ListBandPresentation>(renderer, scene);
    if (!frame || (detached && !frame->ownScene())) return false;
    frame->replay(root.receipt);
    const XpUiPaint bindings{p, nullptr, nullptr,
                             [](void*, uint32_t h, uint32_t gen) -> uint8_t { return gen == 1 && h != 0; }, nullptr};
    auto freeze = [](void* p, ListBandPresentation& frame, const XpUiCommand& c, XpUiRect clip) {
      SleepListLeaf leaf;
      return describe(p, c, leaf) && freezeListLeaf(renderer, frame, c, clip, leaf);
    };
    return frame->prepare(bindings, freeze, true) && frame->reproducesOriginal() &&
           ListBandPresentation::deliver(std::move(frame), use, context, detached);
  }
  static MenuPresentation* record(ListBandPresentation& frame, const XpUiScene& scene, XpUiCommand* spare,
                                  size_t count) {
    static_assert(alignof(MenuPresentation) <= alignof(XpUiCommand));
    if (count * sizeof(XpUiCommand) < sizeof(MenuPresentation)) return nullptr;
    auto* menu = ::new (spare) MenuPresentation{};
    menu->commands = scene.commands;
    menu->receipt.commands = scene.command_count;
    menu->receipt.source = {menu, replay};
    frame.record(menu->receipt);
    return menu;
  }
};
}  // namespace

void recordSettingsRoot(ListBandPresentation& frame, const XpUiScene& scene, void* operands) {
  const auto& storage = *static_cast<SettingsCommandTail*>(operands);
  if (auto* menu = MenuPresentation::record(frame, scene, storage.spare, storage.count)) {
    std::copy_n(storage.labels, 6, menu->labels);
  }
}

void recordNetworkModes(ListBandPresentation& frame, const XpUiScene& scene, void* operands) {
  const auto& storage = *static_cast<NetworkCommandTail*>(operands);
  if (auto* menu = MenuPresentation::record(frame, scene, storage.spare, storage.count)) {
    menu->network = static_cast<NetworkModeSelectionActivity*>(nativeActivity(storage.object));
  }
}

extern "C" void xp_native_menu_forget(const XpUiCommand* commands, size_t count) {
  const auto* source = renderer.presentationSource();
  const auto address = reinterpret_cast<uintptr_t>(source);
  const auto base = reinterpret_cast<uintptr_t>(commands);
  if (source && commands && address >= base && address - base < count * sizeof(*commands)) {
    renderer.forgetPresentation(source);
  }
}
#endif
