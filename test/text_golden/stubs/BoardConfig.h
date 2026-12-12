#pragma once
namespace BoardConfig {
inline bool hasHorizontalKeys() { return true; }
inline bool isEegoA4() { return false; }
struct ViewableInsets {
  int top, right, bottom, left;
};
#ifdef TEST_THEME_PROFILES
inline struct {
#else
inline constexpr struct {
#endif
  ViewableInsets viewableInsets;
  int headerOffsetY = 0;
  int cornerRadius = 0;
  int bottomCornerRadius = 0;
  int statusBarOffsetY = 0;
} ACTIVE{{0, 0, 0, 0}};
}  // namespace BoardConfig
