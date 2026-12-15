// Hold the display busy across actual loop steps, then let one pass drain the queue.
static int queuedTurns() {
  for (int direction : {-1, 1}) {
    EpubReaderActivity reader;
    loop_session::Bridge session(reader);
    const auto step = [&](int press, int pending) {
      ReaderUtils::next = press > 0;
      ReaderUtils::prev = press < 0;
      reader.loop();
      XpEpubTestLoopObservation state{};
      xp_epub_test_loop_observe(session.rust, &state);
      assert(state.manual_turn == pending && !lockDepth && !lockInstances);
      ++clockMs;
    };
    busy = true;
    for (int n = 1; n <= 5; ++n) step(direction, direction * std::min(n, 4));
    step(-direction, direction * 3);
    busy = false;
    lockAvailable = false;
    step(direction, direction * 4);
    lockAvailable = true;
    step(0, 0);
  }
  for (bool loaded : {false, true}) {
    EpubReaderActivity reader;
    reader.pendingManualTurn = 4;
    if (loaded) {
      reader.section->building = true;
      reader.section->pageCount = reader.section->currentPage + 1;
    } else {
      reader.section.reset();
      reader.lastPageTurnTime = clockMs - 999;
    }
    loop_session::Bridge session(reader);
    reader.loop();
    XpEpubTestLoopObservation state{};
    xp_epub_test_loop_observe(session.rust, &state);
    assert(state.manual_turn == (loaded ? 3 : 4));
    if (!loaded) {
      ++clockMs;
      reader.loop();
      xp_epub_test_loop_observe(session.rust, &state);
      assert(state.manual_turn == 0);
    }
  }
  return 0;
}
