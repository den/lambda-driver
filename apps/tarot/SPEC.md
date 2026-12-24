# Tarot app spec

## Platform

- Fork-owned standalone Muse gadget app (WASM) tracked under `apps/tarot`, ESP-Mosaico, 480x480.
- Permissions: `chat.read`, `chat.send`; optional device use: `vibration`.
- Haptics uses the standard `vibration` device (`buzz` action, `ms` float
  parameter in 1..1000 ms). The device is looked up safely at startup and every
  haptic call is a silent no-op when no motor is available.
- CJK/Thai font limit is 20 px through the Lambda TC/Thai fallback. Body text
  uses `FONT_20`, secondary labels use `FONT_16`, and headings are distinguished
  by colour and spacing instead of a larger font.

## Layout and safe area

- The background fills the whole screen. All app content stays inside the 32 px
  corner-safe rectangle: x=32..448, y=32..448. Rotated shuffle and fan cards are
  placed using their rotated bounding boxes so their transformed bounds also
  stay inside that rectangle.
- Fixed-geometry exception: this app is intentionally laid out for the
  ESP-Mosaico's 480x480 panel rather than a responsive layout. It reads
  `sys_info(INFO_SCREEN_WIDTH)` and `sys_info(INFO_SCREEN_HEIGHT)` at startup
  and uses those dimensions for the full-screen background (falling back to
  480x480 when unavailable). It never relies on `INFO_SAFE_INSET`; Mosaico
  reports zero for it.
- Theme, thinking/wait, fan, and reveal screens keep their existing content and
  gain the safe margin without an unrelated visual redesign.
- Reading and suggestion pages:
  - Title: `FONT_20`, gold, x=32, y=32, left aligned.
  - Page counter: `FONT_16`, dim, top-right aligned with the title around
    y=34, formatted as `page/total`.
  - Body: `FONT_20`, pale, left aligned, x=32, width 416, y=72..384 (body
    area 312 px high), line spacing 8. One label per page wraps text naturally
    in CJK, Thai, and mixed text.
  - Paragraph breaks are preserved. Pagination covers all reply content exactly
    once, never splits a UTF-8 character across pages, and never clips or
    overflows the body area.
  - Pagination is measured with `ui_text_height()` against the real body width
    and height (including the 8 px line spacing); it does not use the old
    fixed character-grid pagination.
  - Footer occupies y=400..448. Non-last pages show the applicable previous
    and next controls. The last reading page replaces footer navigation with
    three actions in one row: follow suggestion (`跟建議繼續`), ask new
    direction (`問新方向`), and finish (`完結`). A single-page reading shows
    those actions immediately. The last suggestion page offers starting the
    shuffle (`開始洗牌`), plus previous when needed.
  - Swipe left/right pages forward/back, and swipe-back (right swipe) remains
    available.

## Isolation (behavioural isolation)

- The reader is the AI, through `chat_send`/`chat_open`.
- Each round, the app sends the complete self-contained session record (theme,
  each round's question, cards, positions, upright/reversed) together with an
  explicit instruction to interpret only from this session and not to use any
  earlier memory.
- The AI does not search memory and does not write session content to memory.
  The record lives only in app RAM, does not use `state_save`, and is cleared
  when the app closes.
- Known limit: the conversation remains in Muse chat history and memory sits in
  the context; behavioural isolation is not guaranteed to have zero effect
  (accepted for v1).

## Flow

1. Opening the app starts a new session.
2. Theme input: voice (talk button) or choose a category (感情/事業/財務/健康/
   其他); both are supported.
3. AI reply: suggested reading angle and number of cards to draw (1-5) with
   position names. The structured tail is parsed by the app, e.g.
   `[[TAROT count=3 positions=現況|阻力|建議]]`.
4. Shuffle screen: free gestures (swipe/circles/rubbing) feed touch
   coordinates and timing into the entropy pool; the gesture completion
   threshold is 3500 px of accumulated movement (half the earlier 7000 px
   threshold). Card backs react locally with visible translation, swirl,
   tumble rotation, and separation so they do not clump or leave the safe
   area. Progress reaches 100%, cards gather into a neat centered deck, and
   the app moves straight to cut. Short vibration pulses mark 25%, 50%, and
   75% progress (each milestone at most once per shuffle), and a longer pulse
   marks completion. Skipping uses hardware randomness only.
5. Ordering: entropy plus `sys_random` seeds Fisher-Yates; reversed cards are
   chosen randomly.
6. Cut: two separated side-by-side piles show upper/lower counts that always
   sum to 78, plus a visible cut marker. A horizontal drag that starts in the
   pile area updates and clamps the split to 1..77; touch down on the actual
   cut track or its knob starts split dragging, and tapping the track (with a
   small tolerance around the track itself) jumps the split. Touches that
   start in the title or footer never change the split. Before cutting the
   primary action is 切牌 (secondary 抽牌); cutting applies the
   upper-pile-below-lower-pile rotation and animates the piles merging into the
   merged pile's position, then offers secondary 再切一次 and primary 抽牌.
   Repeated cuts are supported. Confirming a cut gives a short vibration pulse.
7. Draw (fan pick): the fan shows card backs across the safe area; tapping a
   card toggles it and selected cards lift, up to the suggested count.
   Selecting a card gives a short vibration pulse. The 開牌 action reveals all
   picked cards together, showing each position name and plain text card face
   (name, suit, upright/reversed; reversed cards are drawn upside down), and
   解讀 asks for the reading.
8. AI reading: Cantonese colloquial, direct analysis, long text paginated in
   `FONT_20` with the layout above.
9. Ending suggestion: a new direction and new draw count; the user chooses
   follow suggestion, give a new direction, or finish.
10. Every new question reshuffles and cuts again (the previous round's cards
    return to the deck).
11. Unlimited rounds; finishing does not make a session summary.

The shuffle/cut interaction redesign (ticket #30) and vibration feedback
(ticket #31) are implemented as above.

## Limits

- Chat message limit is 4,096 bytes: the app builds each request within that
  limit, keeps a compact session record, preserves the theme line, and trims
  old round summaries at line and UTF-8 character boundaries in long sessions.
- Reading text is paginated and shown a page at a time instead of filling the
  screen at once.
- Reply buffer is 4,096 bytes; pagination preserves the whole stored reply.

## Chat send reliability and retry

- `chat_open()` is idempotent and may fail with `ERR_OFFLINE` while the link is
  not ready. The app tracks whether the chat subscription is open, attempts to
  open it at startup without blocking the theme screen, and retries it before
  every send and retry. If it still fails when sending, the app immediately
  shows the send-failure retry UI instead of waiting for the 45 s reply
  timeout.
- `chat_send` returns a positive operation id on success or a negative `ERR_`
  constant on immediate failure. The app checks that return value, and also
  handles `EV_DONE` errors for the pending operation.
- A reply wait times out after 45 s with no completed Muse reply. A Muse reply
  is accepted only after `EV_DONE` confirms the current `chat_send` operation
  succeeded: stale history `CHAT_DONE` events that arrive before confirmation
  are ignored so lazy or late `chat_open()` history cannot satisfy the wait.
  A completed message from a non-Muse role or an empty message does not
  finish the wait. Live chat activity (`CHAT_TEXT` or an active `CHAT_BUSY`)
  while waiting restarts the 45 s timeout so a streaming reply does not time
  out.
- On an immediate send failure, open failure at send time, `EV_DONE` failure,
  read failure, or timeout, the wait screen shows a Cantonese error message
  plus `重試` (retry) and `返回` (back) actions. Retry resends the same saved
  request without appending to or duplicating the session record; back returns
  to the previous screen. A late Muse reply can still complete a timed-out
  wait after the send was confirmed.
- Failure and unexpected-reply logs contain only static status text (for
  example chat open failure, ignored pre-confirmation/role/empty `CHAT_DONE`,
  and read failure), never the request, session record, reply, or other user
  content.

## UX/UI decisions (2026-12-21, updated 2026-12-24)

- Dark black background with gold lines; reading pages swipe left/right.
- Shuffle copy uses 「洗」 rather than 「捽」; accumulated gesture distance past
  the 3500 px threshold gathers the cards into a centered deck and enters cut
  with progress feedback, while keeping the 「跳過」 control. Cards translate,
  swirl, and tumble locally around the finger with a separation pass so they
  stay spread and inside the rotated safe bounds. There is no separate ready
  pause screen.
- Cut uses two separated piles with counts and a marker, direct drag/track/
  knob split selection, primary/secondary actions before and after cutting, a
  merge animation, and repeatable cutting. The hint copy mentions dragging
  either the piles or the slider.
- Drawing uses the fan pick layout (3B): tap card backs in the fan to pick the
  required number of cards (selected cards lift), then confirm to reveal all
  positions together, reducing transitions.
- Reversed cards are truly drawn upside down using a 180-degree
  `P_TRANSFORM_ROTATION` (style rotation values are degrees, not 0.1-degree
  LVGL units).
- Reading and suggestion replies use naturally wrapped labels with measured
  pagination, a top title and page counter, and a footer for navigation or
  ending actions.
- Haptic moments: short pulses at shuffle 25%, 50%, and 75% (deduplicated per
  milestone), a longer pulse at shuffle completion, a short pulse on cut
  confirmation, and a short pulse on card selection. Durations stay within
  1..1000 ms and are sent as the buzz action's single float `ms` parameter;
  without a vibration device the app behaves identically with no-op haptics.
