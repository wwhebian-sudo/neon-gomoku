/*
 * NEON GOMOKU - CoreP4X 霓虹五子棋
 * ---------------------------------------------------------------------------
 * 硬件 : M5Stack CoreP4X (ESP32-P4, 480x480 多点触控)
 * 玩法 : 15x15 五子棋，支持人机对战 / 双人对战；人机三档 AI。
 *        点击交叉点落子，支持悔棋、重开、胜利连线、粒子特效与音效（无背景音乐）。
 * 视觉 : 霓虹棋盘 / 发光棋子 / 高光与阴影 / 最后一手呼吸提示 / 胜利光带
 *
 * 串口 115200 命令:
 *   help | info | mode <0|1> | diff <1-3> | first <0|1>
 *   new | undo | move <x> <y> | ai | stats | reset
 *   sound <0|1> | vol <0-255> | tone <freq>
 *
 * 编译: arduino-cli compile --fqbn m5stack:esp32:m5stack_corep4x
 * 依赖: M5Stack 板卡包 >= 3.3.10, M5Unified >= 0.3.1, M5GFX >= 0.3.1
 */

#include <M5Unified.h>
#include <M5GFX.h>
#include <Preferences.h>
#include <math.h>
#include <string.h>

// Arduino 会自动生成函数原型；Note 必须先于 playSeq 可见
struct Note { uint16_t freq; uint16_t ms; };  // freq=0 表示停顿
struct UiRect { int x, y, w, h; };  // 放顶部：Arduino 自动原型会先于下方定义

// ---------------- 布局 ----------------
static constexpr int    N        = 15;
static constexpr float  CELL     = 26.0f;
static constexpr float  OX       = 58.0f;
static constexpr float  OY       = 58.0f;
static constexpr float  STONE_R  = 10.5f;
static constexpr int    W = 480, H = 480;
static constexpr uint32_t FRAME_MS = 16;  // ~60fps

static inline int cellX(int i) { return (int)(OX + i * CELL); }
static inline int cellY(int i) { return (int)(OY + i * CELL); }

// ---------------- 类型 ----------------
enum class Screen : uint8_t { Menu, Play, Result };
enum class Mode   : uint8_t { PVE, PVP };

static const int8_t EMPTY = 0;
static const int8_t STONE_BLACK = 1;
static const int8_t STONE_WHITE = 2;

static inline int8_t other(int8_t p) { return p == STONE_BLACK ? STONE_WHITE : STONE_BLACK; }

static const UiRect R_MODE  = {40, 142, 400, 58};
static const UiRect R_DIFF  = {40, 212, 400, 58};
static const UiRect R_FIRST = {40, 282, 400, 58};
static const UiRect R_START = {40, 360, 400, 58};
static const UiRect R_UNDO  = {320, 7, 68, 34};
static const UiRect R_MENU  = {396, 7, 76, 34};
static const UiRect R_AGAIN = {70, 318, 340, 54};
static const UiRect R_BACK  = {70, 384, 340, 54};

struct Move { uint8_t x, y, p; };
struct Particle { float x, y, vx, vy; uint16_t col; uint8_t life, maxLife; };

// ---------------- 状态 ----------------
static M5Canvas canvas(&M5.Display);
static M5Canvas bg(&M5.Display);
static Preferences prefs;

static int8_t board[N][N];
static uint8_t anim[N][N];          // 落子动画剩余帧数
static Move hist[N * N];
static int histLen = 0;

static Screen screen = Screen::Menu;
static Mode   mode   = Mode::PVE;
static int    difficulty = 2;       // 1 轻松 / 2 普通 / 3 大师
static bool   humanFirst = true;
static int8_t humanColor = STONE_BLACK;
static int8_t aiColor = STONE_WHITE;
static int8_t turn = STONE_BLACK;
static int8_t resultWinner = EMPTY;

static bool aiPending = false;
static uint32_t tAiAt = 0;
static uint32_t tStart = 0;
static uint32_t bootAt = 0;

static int lastX = -1, lastY = -1;
static int hoverX = -1, hoverY = -1;
static int winLine[5][2];
static int winLen = 0;

static int wins = 0, losses = 0;
static bool wasTouched = false;

static Particle parts[100];
static uint8_t partHead = 0;

static uint32_t rngState = 1;

// 音频（仅音效，无背景音乐）
static bool soundOn = true;
static const Note *fxSeq = nullptr;
static uint8_t fxLen = 0, fxIdx = 0;
static uint32_t tNextFx = 0;

static constexpr int CH_FX = 1;
static uint32_t lastSfxAt = 0;

// 颜色
static uint16_t C_BG_TOP, C_BG_BOT, C_PANEL, C_BOARD, C_GRID, C_STAR;
static uint16_t C_CYAN, C_AMBER, C_TEXT, C_DIM, C_SHADOW;
static uint16_t C_B_FACE, C_B_EDGE, C_B_HI;
static uint16_t C_W_FACE, C_W_EDGE, C_W_HI;
static uint16_t C_GLOW, C_RED, C_GREEN;

// ---------------- 工具 ----------------
static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

static uint16_t mix565(uint16_t a, uint16_t b, float t) {
  t = clampf(t, 0.0f, 1.0f);
  int ar = (a >> 11) & 31, ag = (a >> 5) & 63, ab = a & 31;
  int br = (b >> 11) & 31, bg = (b >> 5) & 63, bb = b & 31;
  int r  = ar + (int)((br - ar) * t);
  int g  = ag + (int)((bg - ag) * t);
  int bl = ab + (int)((bb - ab) * t);
  return (uint16_t)((r << 11) | (g << 5) | bl);
}

static uint32_t rnd32() {
  rngState ^= rngState << 13;
  rngState ^= rngState >> 17;
  rngState ^= rngState << 5;
  return rngState;
}

static bool pointInRect(int x, int y, const UiRect &r) {
  return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static bool screenToCell(int sx, int sy, int &gx, int &gy) {
  int x = (int)lroundf(((float)sx - OX) / CELL);
  int y = (int)lroundf(((float)sy - OY) / CELL);
  if (x < 0 || x >= N || y < 0 || y >= N) return false;
  float dx = fabsf((float)sx - (OX + x * CELL));
  float dy = fabsf((float)sy - (OY + y * CELL));
  if (dx > CELL * 0.55f || dy > CELL * 0.55f) return false;
  gx = x; gy = y;
  return true;
}

// ---------------- 成绩 ----------------
static void loadStats() {
  prefs.begin("neongomoku", true);
  wins   = prefs.getInt("win", 0);
  losses = prefs.getInt("loss", 0);
  prefs.end();
}

static void saveStats() {
  prefs.begin("neongomoku", false);
  prefs.putInt("win", wins);
  prefs.putInt("loss", losses);
  prefs.end();
}

static void clearStats() {
  prefs.begin("neongomoku", false);
  prefs.clear();
  prefs.end();
  wins = losses = 0;
}

// ---------------- 音频 ----------------
static const Note PLACE_B[] = { {220,55},{110,70} };
static const Note PLACE_W[] = { {330,55},{165,70} };
static const Note WIN_FX[]  = { {523,100},{659,100},{784,100},{1047,110},{1319,260} };
static const Note LOSE_FX[] = { {392,130},{330,130},{262,260} };
static const Note MENU_FX[] = { {880,60},{1175,100} };
static const Note BAD_FX[]  = { {140,90},{90,130} };
static const Note UNDO_FX[] = { {740,70},{520,110} };

static void playFx(const Note *s, uint8_t len) {
  fxSeq = s; fxLen = len; fxIdx = 0; tNextFx = millis();
}

static void toneFx(int f, uint32_t ms) {
  if (soundOn) M5.Speaker.tone(f, ms, CH_FX);
}

static void sfxPlace(int8_t p) {
  if (!soundOn) return;
  playFx(p == STONE_BLACK ? PLACE_B : PLACE_W, sizeof(PLACE_B) / sizeof(PLACE_B[0]));
}

static void sfxWin()  { if (soundOn) playFx(WIN_FX,  sizeof(WIN_FX)/sizeof(WIN_FX[0])); }
static void sfxLose() { if (soundOn) playFx(LOSE_FX, sizeof(LOSE_FX)/sizeof(LOSE_FX[0])); }
static void sfxMenu() { if (soundOn) playFx(MENU_FX, sizeof(MENU_FX)/sizeof(MENU_FX[0])); }
static void sfxBad() {
  if (!soundOn || millis() - lastSfxAt < 160) return;
  lastSfxAt = millis();
  playFx(BAD_FX, sizeof(BAD_FX)/sizeof(BAD_FX[0]));
}
static void sfxUndo() { if (soundOn) playFx(UNDO_FX, sizeof(UNDO_FX)/sizeof(UNDO_FX[0])); }

// 音效队列：非阻塞逐 note 播放；没有背景音乐
static void updateAudio(uint32_t now) {
  if (!soundOn) return;

  if (fxSeq && now >= tNextFx) {
    if (fxIdx >= fxLen) fxSeq = nullptr;
    else {
      Note n = fxSeq[fxIdx++];
      if (n.freq) M5.Speaker.tone(n.freq, n.ms, CH_FX, true);
      else M5.Speaker.stop(CH_FX);
      tNextFx = now + n.ms + 15;
    }
  }
}

// ---------------- 粒子 ----------------
static void spawnParticles(float x, float y, uint16_t col, int n, float spd) {
  for (int i = 0; i < n; ++i) {
    float a = (float)(rnd32() % 360) * 0.0174533f;
    float s = spd * (0.3f + (float)(rnd32() % 100) / 100.0f);
    Particle &p = parts[partHead];
    p.x = x; p.y = y;
    p.vx = cosf(a) * s; p.vy = sinf(a) * s;
    p.col = col;
    p.maxLife = 32 + (uint8_t)(rnd32() % 36);
    p.life = p.maxLife;
    partHead = (partHead + 1) % 100;
  }
}

static void updateParticles() {
  for (int i = 0; i < 100; ++i) {
    Particle &p = parts[i];
    if (!p.life) continue;
    p.x += p.vx * 0.033f;
    p.y += p.vy * 0.033f;
    p.vx *= 0.94f; p.vy *= 0.94f;
    --p.life;
  }
}

static void updateAnim() {
  for (int y = 0; y < N; ++y)
    for (int x = 0; x < N; ++x)
      if (anim[y][x]) --anim[y][x];
}

// ---------------- 胜负判断 ----------------
static const int DX[4] = {1, 0, 1, 1};
static const int DY[4] = {0, 1, 1, -1};

static int8_t pieceAt(int x, int y) {
  if (x < 0 || x >= N || y < 0 || y >= N) return -1;  // 边界视为堵住
  return board[y][x];
}

static bool isWinAt(int x, int y, int8_t p) {
  for (int d = 0; d < 4; ++d) {
    int c = 1;
    for (int k = 1; k <= 4; ++k) {
      if (pieceAt(x + DX[d]*k, y + DY[d]*k) == p) ++c; else break;
    }
    for (int k = 1; k <= 4; ++k) {
      if (pieceAt(x - DX[d]*k, y - DY[d]*k) == p) ++c; else break;
    }
    if (c >= 5) return true;
  }
  return false;
}

static bool findWinLine(int x, int y, int8_t p) {
  winLen = 0;
  for (int d = 0; d < 4; ++d) {
    int xs[9], ys[9], n = 0;
    for (int k = -4; k <= 4; ++k) {
      int cx = x + DX[d]*k, cy = y + DY[d]*k;
      if (pieceAt(cx, cy) == p) { xs[n] = cx; ys[n] = cy; ++n; }
    }
    if (n >= 5) {
      // 取连续 5 子中覆盖最后一手的一段
      int bestS = 0;
      for (int s = 0; s + 5 <= n; ++s) {
        bool covers = false;
        for (int i = s; i < s + 5; ++i)
          if (xs[i] == x && ys[i] == y) covers = true;
        if (covers) { bestS = s; break; }
      }
      for (int i = 0; i < 5; ++i) {
        winLine[i][0] = xs[bestS + i];
        winLine[i][1] = ys[bestS + i];
      }
      winLen = 5;
      return true;
    }
  }
  return false;
}

static bool boardFull() {
  for (int y = 0; y < N; ++y)
    for (int x = 0; x < N; ++x)
      if (board[y][x] == EMPTY) return false;
  return true;
}

// ---------------- AI ----------------
static int lineScore(int x, int y, int8_t p, int d) {
  char s[10];
  s[4] = 'x';
  for (int k = -4; k <= 4; ++k) {
    if (k == 0) continue;
    int8_t v = pieceAt(x + DX[d]*k, y + DY[d]*k);
    s[k + 4] = (v == p) ? 'x' : (v == EMPTY ? '.' : 'o');
  }
  s[9] = 0;

  if (strstr(s, "xxxxx"))   return 1000000;
  if (strstr(s, ".xxxx."))  return 120000;
  if (strstr(s, ".xxx.x.") || strstr(s, ".xx.xx.") || strstr(s, ".x.xxx.")) return 80000;
  if (strstr(s, "xxxx.")  || strstr(s, ".xxxx")  ||
      strstr(s, "xxx.x")  || strstr(s, "xx.xx")  || strstr(s, "x.xxx")) return 16000;
  if (strstr(s, ".xxx."))  return 7000;
  if (strstr(s, ".xx.x.") || strstr(s, ".x.xx.")) return 5000;
  if (strstr(s, "xxx")    || strstr(s, "xx.x") || strstr(s, "x.xx")) return 1400;
  if (strstr(s, ".xx."))   return 520;
  if (strstr(s, ".x.x."))  return 380;
  if (strstr(s, "xx")     || strstr(s, "x.x")) return 140;
  return 12;
}

static int pointScore(int x, int y, int8_t p) {
  int s = 0;
  for (int d = 0; d < 4; ++d) s += lineScore(x, y, p, d);
  int cb = (N - 1 - abs(x - N/2)) + (N - 1 - abs(y - N/2));
  return s + cb * 4;
}

static bool hasNeighbor(int x, int y) {
  for (int dy = -2; dy <= 2; ++dy)
    for (int dx = -2; dx <= 2; ++dx)
      if (dx || dy) {
        int nx = x + dx, ny = y + dy;
        if (nx >= 0 && nx < N && ny >= 0 && ny < N && board[ny][nx] != EMPTY)
          return true;
      }
  return false;
}

static int gatherCandidates(uint8_t *xs, uint8_t *ys, int maxN) {
  if (histLen == 0) { xs[0] = ys[0] = N/2; return 1; }
  int n = 0;
  for (int y = 0; y < N; ++y)
    for (int x = 0; x < N; ++x)
      if (board[y][x] == EMPTY && hasNeighbor(x, y) && n < maxN) {
        xs[n] = x; ys[n] = y; ++n;
      }
  return n;
}

static int chooseAiMove() {
  uint8_t xs[N*N], ys[N*N];
  int n = gatherCandidates(xs, ys, N*N);
  if (n <= 0) return -1;

  int8_t human = other(aiColor);

  // 立即获胜 / 必须封堵
  for (int i = 0; i < n; ++i)
    if (pointScore(xs[i], ys[i], aiColor) >= 1000000) return ys[i] * N + xs[i];
  for (int i = 0; i < n; ++i)
    if (pointScore(xs[i], ys[i], human) >= 1000000) return ys[i] * N + xs[i];

  if (difficulty == 1) {
    // 轻松：从前 6 个合理点里随机，留出犯错空间
    int idxs[6]; int scores[6]; int m = 0;
    for (int i = 0; i < n; ++i) {
      int sc = pointScore(xs[i], ys[i], aiColor) + pointScore(xs[i], ys[i], human);
      if (m < 6) { idxs[m] = i; scores[m] = sc; ++m; }
      else {
        int worst = 0;
        for (int j = 1; j < 6; ++j) if (scores[j] < scores[worst]) worst = j;
        if (sc > scores[worst]) { idxs[worst] = i; scores[worst] = sc; }
      }
    }
    int pick = rnd32() % (uint32_t)m;
    int i = idxs[pick];
    return ys[i] * N + xs[i];
  }

  if (difficulty == 2) {
    int best = -1; long bestScore = -1;
    for (int i = 0; i < n; ++i) {
      int atk = pointScore(xs[i], ys[i], aiColor);
      int def = pointScore(xs[i], ys[i], human);
      long sc = atk + (long)(def * 1.05f) + (long)(rnd32() % 90);
      if (sc > bestScore) { bestScore = sc; best = i; }
    }
    return ys[best] * N + xs[best];
  }

  // 大师：两层搜索。先取启发式前 10，再评估对手最强应手。
  struct Cand { int i; long sc; };
  Cand top[10]; int m = 0;
  for (int i = 0; i < n; ++i) {
    long sc = pointScore(xs[i], ys[i], aiColor) + (long)(pointScore(xs[i], ys[i], human) * 1.05f);
    if (m < 10) { top[m].i = i; top[m].sc = sc; ++m; }
    else {
      int worst = 0;
      for (int j = 1; j < 10; ++j) if (top[j].sc < top[worst].sc) worst = j;
      if (sc > top[worst].sc) { top[worst].i = i; top[worst].sc = sc; }
    }
  }

  int bestI = top[0].i;
  long bestVal = -1;
  for (int t = 0; t < m; ++t) {
    int i = top[t].i;
    int x = xs[i], y = ys[i];
    board[y][x] = aiColor;
    if (isWinAt(x, y, aiColor)) { board[y][x] = EMPTY; return y * N + x; }

    uint8_t cx2[N*N], cy2[N*N];
    int n2 = gatherCandidates(cx2, cy2, N*N);
    int oppBest = 0;
    for (int j = 0; j < n2; ++j) {
      int s = pointScore(cx2[j], cy2[j], human);
      if (s > oppBest) oppBest = s;
    }
    board[y][x] = EMPTY;

    long val = top[t].sc - (long)(oppBest * 0.72f);
    if (val > bestVal) { bestVal = val; bestI = i; }
  }
  return ys[bestI] * N + xs[bestI];
}

// ---------------- 流程 ----------------
static void clearBoard() {
  memset(board, 0, sizeof(board));
  memset(anim, 0, sizeof(anim));
  histLen = 0;
  lastX = lastY = -1;
  hoverX = hoverY = -1;
  winLen = 0;
  resultWinner = EMPTY;
  aiPending = false;
  memset(parts, 0, sizeof(parts));
}

static void scheduleAi(uint32_t delayMs = 260) {
  aiPending = true;
  tAiAt = millis() + delayMs;
}

static void newGame() {
  clearBoard();
  humanColor = humanFirst ? STONE_BLACK : STONE_WHITE;
  aiColor = other(humanColor);
  turn = STONE_BLACK;              // 黑棋先手
  tStart = millis();
  screen = Screen::Play;
  sfxMenu();
  if (mode == Mode::PVE && turn == aiColor) scheduleAi(420);
}

static void placeStone(int x, int y, int8_t p) {
  if (x < 0 || x >= N || y < 0 || y >= N || board[y][x] != EMPTY) return;
  board[y][x] = p;
  anim[y][x] = 12;
  hist[histLen].x = x; hist[histLen].y = y; hist[histLen].p = p; ++histLen;
  lastX = x; lastY = y;

  sfxPlace(p);
  uint16_t spark = (p == STONE_BLACK) ? C_CYAN : C_AMBER;
  spawnParticles(cellX(x), cellY(y), spark, 10, 55);

  if (findWinLine(x, y, p)) {
    resultWinner = p;
    screen = Screen::Result;
    int x1 = cellX(winLine[0][0]), y1 = cellY(winLine[0][1]);
    int x2 = cellX(winLine[4][0]), y2 = cellY(winLine[4][1]);
    spawnParticles(x1, y1, C_GLOW, 40, 190);
    spawnParticles(x2, y2, C_AMBER, 40, 190);
    if (mode == Mode::PVE) {
      if (p == humanColor) { ++wins; sfxWin(); }
      else { ++losses; sfxLose(); }
      saveStats();
    } else {
      sfxWin();
    }
    return;
  }

  if (boardFull()) {
    resultWinner = EMPTY;
    screen = Screen::Result;
    sfxLose();
    return;
  }

  turn = other(p);
  if (mode == Mode::PVE && turn == aiColor) scheduleAi();
}

static void doAiMove() {
  aiPending = false;
  if (screen != Screen::Play) return;
  int idx = chooseAiMove();
  if (idx < 0) return;
  placeStone(idx % N, idx / N, aiColor);
}

static void undoMove() {
  if (screen != Screen::Play) return;
  aiPending = false;
  int pops = 1;
  if (mode == Mode::PVE && histLen > 0 && hist[histLen - 1].p == aiColor) pops = 2;
  if (histLen < pops) pops = histLen;
  if (pops <= 0) { sfxBad(); return; }

  for (int i = 0; i < pops; ++i) {
    Move m = hist[histLen - 1];
    board[m.y][m.x] = EMPTY;
    anim[m.y][m.x] = 0;
    --histLen;
  }
  winLen = 0;
  if (histLen > 0) {
    Move m = hist[histLen - 1];
    lastX = m.x; lastY = m.y;
    turn = other(m.p);
  } else {
    lastX = lastY = -1;
    turn = STONE_BLACK;
  }
  sfxUndo();
}

// ---------------- 绘制 ----------------
static void buildBackdrop() {
  for (int y = 0; y < H; ++y)
    bg.drawFastHLine(0, y, W, mix565(C_BG_TOP, C_BG_BOT, (float)y / (H - 1)));

  uint32_t s = 0x1234567u;
  for (int i = 0; i < 54; ++i) {
    s ^= s << 13; s ^= s >> 17; s ^= s << 5; int x = (int)(s % W);
    s ^= s << 13; s ^= s >> 17; s ^= s << 5; int y = (int)(s % H);
    bg.fillCircle(x, y, 1, mix565(C_BG_BOT, C_CYAN, 0.35f));
  }

  int span = (N - 1) * (int)CELL;
  bg.fillRoundRect(OX - 16, OY - 16, span + 32, span + 32, 14, C_PANEL);
  bg.drawRoundRect(OX - 16, OY - 16, span + 32, span + 32, 14, mix565(C_BG_BOT, C_CYAN, 0.35f));
  bg.fillRect(OX - 6, OY - 6, span + 12, span + 12, C_BOARD);
  bg.drawRect(OX - 6, OY - 6, span + 12, span + 12, mix565(C_BOARD, C_AMBER, 0.28f));

  for (int i = 0; i < N; ++i) {
    bg.drawFastVLine(OX + i * CELL, OY, span, C_GRID);
    bg.drawFastHLine(OX, OY + i * CELL, span, C_GRID);
  }

  const int stars[5][2] = {{3,3},{11,3},{7,7},{3,11},{11,11}};
  for (auto &p : stars) bg.fillCircle(OX + p[0]*CELL, OY + p[1]*CELL, 2, C_STAR);
}

static void drawGlowLine(int x1, int y1, int x2, int y2) {
  canvas.drawLine(x1, y1 - 2, x2, y2 - 2, mix565(C_BG_BOT, C_AMBER, 0.18f));
  canvas.drawLine(x1, y1 + 2, x2, y2 + 2, mix565(C_BG_BOT, C_AMBER, 0.18f));
  canvas.drawLine(x1, y1 - 1, x2, y2 - 1, mix565(C_BG_BOT, C_AMBER, 0.45f));
  canvas.drawLine(x1, y1 + 1, x2, y2 + 1, mix565(C_BG_BOT, C_AMBER, 0.45f));
  canvas.drawLine(x1, y1, x2, y2, C_AMBER);
}

static void drawStones(uint32_t t) {
  for (int y = 0; y < N; ++y) {
    for (int x = 0; x < N; ++x) {
      int8_t p = board[y][x];
      if (p == EMPTY) continue;
      float f = anim[y][x] ? (1.0f - (float)anim[y][x] / 12.0f) : 1.0f;
      int r = (int)(STONE_R * (0.55f + 0.45f * f));
      if (r < 2) continue;
      int sx = cellX(x), sy = cellY(y);

      canvas.fillCircle(sx + 2, sy + 3, r + 1, C_SHADOW);
      if (p == STONE_BLACK) {
        canvas.fillCircle(sx, sy, r + 1, C_B_EDGE);
        canvas.fillCircle(sx, sy, r, C_B_FACE);
        canvas.fillCircle(sx - r/3, sy - r/3, max(1, r/4), C_B_HI);
      } else {
        canvas.fillCircle(sx, sy, r + 1, C_W_EDGE);
        canvas.fillCircle(sx, sy, r, C_W_FACE);
        canvas.fillCircle(sx - r/3, sy - r/3, max(1, r/4), C_W_HI);
      }
    }
  }

  // 最后一手呼吸提示
  if (lastX >= 0 && lastY >= 0) {
    int sx = cellX(lastX), sy = cellY(lastY);
    float pulse = 0.5f + 0.5f * sinf((float)t * 0.006f);
    canvas.drawCircle(sx, sy, (int)(STONE_R + 3 + pulse * 2), mix565(C_BG_BOT, C_CYAN, 0.55f));
    canvas.drawCircle(sx, sy, (int)(STONE_R + 5 + pulse * 2), mix565(C_BG_BOT, C_CYAN, 0.25f));
  }

  // 胜利光带
  if (winLen == 5)
    drawGlowLine(cellX(winLine[0][0]), cellY(winLine[0][1]),
                 cellX(winLine[4][0]), cellY(winLine[4][1]));

  // 悬停落点
  if (screen == Screen::Play && hoverX >= 0 && !aiPending && board[hoverY][hoverX] == EMPTY) {
    int sx = cellX(hoverX), sy = cellY(hoverY);
    float pulse = 0.5f + 0.5f * sinf((float)t * 0.008f);
    canvas.drawCircle(sx, sy, (int)(STONE_R + 2 + pulse * 2), mix565(C_BG_BOT, C_AMBER, 0.6f));
    canvas.drawCircle(sx, sy, (int)(STONE_R + 5 + pulse * 2), mix565(C_BG_BOT, C_AMBER, 0.25f));
  }
}

static void drawParticles() {
  for (int i = 0; i < 100; ++i) {
    Particle &p = parts[i];
    if (!p.life) continue;
    float f = (float)p.life / (float)p.maxLife;
    canvas.fillCircle((int)p.x, (int)p.y, (int)(1 + f * 2), mix565(C_BOARD, p.col, f));
  }
}

static void fmtTime(char *buf, size_t n, uint32_t ms) {
  uint32_t s = ms / 1000;
  snprintf(buf, n, "%02u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
}

static void drawButton(const UiRect &r, const char *label, uint16_t col, bool active, uint32_t t) {
  float pulse = 0.5f + 0.5f * sinf((float)t * 0.005f);
  uint16_t fill = mix565(C_BG_TOP, col, active ? 0.28f + pulse * 0.08f : 0.10f);
  canvas.fillRoundRect(r.x, r.y, r.w, r.h, 9, fill);
  canvas.drawRoundRect(r.x, r.y, r.w, r.h, 9, active ? col : mix565(C_BG_BOT, col, 0.55f));
  canvas.setFont(&fonts::FreeSansBold9pt7b);
  canvas.setTextDatum(middle_center);
  canvas.setTextColor(active ? C_TEXT : mix565(C_TEXT, col, 0.6f));
  canvas.drawString(label, r.x + r.w / 2, r.y + r.h / 2);
}

static void drawHUD(uint32_t t) {
  char tb[16];
  fmtTime(tb, sizeof(tb), millis() - tStart);

  canvas.fillRect(0, 0, W, 48, mix565(C_BG_TOP, C_BG_BOT, 0.72f));
  canvas.drawFastHLine(0, 48, W, mix565(C_BG_BOT, C_CYAN, 0.35f));

  canvas.setFont(&fonts::FreeSansBold12pt7b);
  canvas.setTextDatum(middle_left);
  canvas.setTextColor(C_CYAN);
  canvas.drawString("NEON GOMOKU", 8, 15);

  canvas.setFont(&fonts::FreeSansBold9pt7b);
  canvas.setTextColor(C_DIM);
  const char *modeTxt = (mode == Mode::PVE) ? "PVE" : "PVP";
  char info[40];
  snprintf(info, sizeof(info), "%s  %s  #%d", modeTxt,
           difficulty == 1 ? "EASY" : (difficulty == 2 ? "NORMAL" : "MASTER"), histLen);
  canvas.drawString(info, 9, 34);

  // 当前回合
  int px = 150, py = 24;
  canvas.fillCircle(px, py, 7, turn == STONE_BLACK ? C_B_EDGE : C_W_EDGE);
  canvas.fillCircle(px, py, 5, turn == STONE_BLACK ? C_B_FACE : C_W_FACE);
  canvas.setTextDatum(middle_left);
  canvas.setTextColor(C_TEXT);
  if (aiPending) {
    int dots = 1 + (int)((t / 260) % 3);
    char s[24]; snprintf(s, sizeof(s), "AI THINKING%.*s", dots, "...");
    canvas.drawString(s, px + 14, 24);
  } else {
    const char *name = (mode == Mode::PVP)
      ? (turn == STONE_BLACK ? "BLACK TURN" : "WHITE TURN")
      : (turn == humanColor ? "YOUR TURN" : "AI TURN");
    canvas.drawString(name, px + 14, 24);
  }

  canvas.setTextDatum(middle_right);
  canvas.setTextColor(C_DIM);
  canvas.drawString(tb, 300, 15);

  drawButton(R_UNDO, "UNDO", C_CYAN, false, t);
  drawButton(R_MENU, "MENU", C_AMBER, false, t);

  canvas.fillRect(0, H - 34, W, 34, mix565(C_BG_TOP, C_BG_BOT, 0.72f));
  canvas.drawFastHLine(0, H - 34, W, mix565(C_BG_BOT, C_CYAN, 0.35f));
  canvas.setFont(&fonts::FreeSansBold9pt7b);
  canvas.setTextDatum(middle_left);
  canvas.setTextColor(C_DIM);
  char stat[64];
  snprintf(stat, sizeof(stat), "WINS %d   LOSS %d   SOUND %s",
           wins, losses, soundOn ? "ON" : "OFF");
  canvas.drawString(stat, 10, H - 17);
  canvas.setTextDatum(middle_right);
  canvas.setTextColor(mix565(C_DIM, C_AMBER, 0.5f));
  canvas.drawString("TAP CROSSING TO PLACE", 472, H - 17);
}

static void drawMenu(uint32_t t) {
  canvas.fillRect(0, 0, W, H, mix565(C_BG_TOP, C_BG_BOT, 0.55f));

  canvas.setTextDatum(middle_center);
  canvas.setFont(&fonts::Orbitron_Light_24);
  for (int dy = -2; dy <= 2; ++dy)
    for (int dx = -2; dx <= 2; ++dx)
      if (dx || dy) canvas.drawString("NEON GOMOKU", W/2 + dx, 78 + dy, mix565(C_BG_BOT, C_CYAN, 0.10f));
  canvas.setTextColor(C_CYAN);
  canvas.drawString("NEON GOMOKU", W/2, 78);

  canvas.setFont(&fonts::FreeSansBold9pt7b);
  canvas.setTextColor(C_DIM);
  canvas.drawString("FIVE IN A ROW  /  15 x 15", W/2, 112);

  char s[64];
  snprintf(s, sizeof(s), "MODE  :  %s", mode == Mode::PVE ? "HUMAN  vs  AI" : "TWO PLAYERS");
  drawButton(R_MODE, s, C_CYAN, true, t);

  if (mode == Mode::PVE) {
    snprintf(s, sizeof(s), "AI LEVEL  :  %s",
             difficulty == 1 ? "EASY" : (difficulty == 2 ? "NORMAL" : "MASTER"));
    drawButton(R_DIFF, s, C_AMBER, false, t);
    snprintf(s, sizeof(s), "FIRST MOVE  :  %s", humanFirst ? "YOU (BLACK)" : "AI (BLACK)");
    drawButton(R_FIRST, s, C_GREEN, false, t);
  } else {
    drawButton(R_DIFF, "BLACK MOVES FIRST", C_AMBER, false, t);
    drawButton(R_FIRST, "NO AI  /  SAME SCREEN", C_GREEN, false, t);
  }

  drawButton(R_START, "START GAME", C_CYAN, true, t);

  canvas.setTextDatum(middle_center);
  canvas.setTextColor(C_DIM);
  snprintf(s, sizeof(s), "RECORD   WIN %d   /   LOSS %d", wins, losses);
  canvas.drawString(s, W/2, 446);
  canvas.setTextColor(mix565(C_DIM, C_AMBER, 0.4f));
  canvas.drawString("TAP A CARD TO CHANGE  /  SERIAL: help", W/2, 466);
}

static void drawResult(uint32_t t) {
  canvas.fillRect(0, 0, W, H, mix565(C_BG_TOP, C_BG_BOT, 0.62f));
  canvas.fillRoundRect(36, 118, 408, 360, 16, mix565(C_BG_TOP, C_BG_BOT, 0.92f));
  canvas.drawRoundRect(36, 118, 408, 360, 16, mix565(C_BG_BOT, C_CYAN, 0.45f));

  canvas.setTextDatum(middle_center);
  canvas.setFont(&fonts::Orbitron_Light_24);
  if (resultWinner == EMPTY) canvas.setTextColor(C_AMBER);
  else if (mode == Mode::PVE && resultWinner == aiColor) canvas.setTextColor(C_RED);
  else canvas.setTextColor(C_CYAN);
  canvas.drawString(resultWinner == EMPTY ? "DRAW" : "FIVE IN A ROW!", W/2, 166);

  canvas.setFont(&fonts::FreeSansBold12pt7b);
  canvas.setTextColor(C_TEXT);
  if (resultWinner == EMPTY) {
    canvas.drawString("BOARD FULL", W/2, 206);
  } else if (mode == Mode::PVE) {
    canvas.drawString(resultWinner == humanColor ? "YOU WIN" : "AI WINS", W/2, 206);
  } else {
    canvas.drawString(resultWinner == STONE_BLACK ? "BLACK WINS" : "WHITE WINS", W/2, 206);
  }

  canvas.setFont(&fonts::FreeSansBold9pt7b);
  canvas.setTextColor(C_DIM);
  char s[64];
  snprintf(s, sizeof(s), "MOVES %d   /   WINS %d   LOSS %d", histLen, wins, losses);
  canvas.drawString(s, W/2, 244);

  drawButton(R_AGAIN, "PLAY AGAIN", C_CYAN, true, t);
  drawButton(R_BACK, "BACK TO MENU", C_AMBER, false, t);
}

static void render(uint32_t t) {
  bg.pushSprite(&canvas, 0, 0);
  if (screen == Screen::Menu) {
    drawMenu(t);
  } else {
    drawStones(t);
    drawParticles();
    drawHUD(t);
    if (screen == Screen::Result) drawResult(t);
  }
  canvas.pushSprite(0, 0);
}

// ---------------- 输入 ----------------
static void handleMenuTouch(int x, int y) {
  if (pointInRect(x, y, R_MODE)) {
    mode = (mode == Mode::PVE) ? Mode::PVP : Mode::PVE;
    sfxMenu();
  } else if (mode == Mode::PVE && pointInRect(x, y, R_DIFF)) {
    difficulty = difficulty >= 3 ? 1 : difficulty + 1;
    sfxMenu();
  } else if (mode == Mode::PVE && pointInRect(x, y, R_FIRST)) {
    humanFirst = !humanFirst;
    sfxMenu();
  } else if (pointInRect(x, y, R_START)) {
    newGame();
  }
}

static void handleTouch() {
  M5.update();
  bool touched = M5.Touch.getCount() > 0;
  int tx = -1, ty = -1;
  if (touched) {
    auto &d = M5.Touch.getDetail(0);
    tx = d.x; ty = d.y;
    int gx, gy;
    if (screenToCell(tx, ty, gx, gy)) { hoverX = gx; hoverY = gy; }
  }

  if (touched && !wasTouched && millis() - bootAt > 900) {
    if (screen == Screen::Menu) {
      handleMenuTouch(tx, ty);
    } else if (screen == Screen::Result) {
      if (pointInRect(tx, ty, R_AGAIN)) newGame();
      else if (pointInRect(tx, ty, R_BACK)) { screen = Screen::Menu; sfxMenu(); }
    } else if (screen == Screen::Play) {
      if (pointInRect(tx, ty, R_UNDO)) {
        undoMove();
      } else if (pointInRect(tx, ty, R_MENU)) {
        screen = Screen::Menu;
        aiPending = false;
        sfxMenu();
      } else if (aiPending) {
        sfxBad();
      } else {
        int gx, gy;
        if (screenToCell(tx, ty, gx, gy)) {
          if (board[gy][gx] != EMPTY) sfxBad();
          else placeStone(gx, gy, turn);
        }
      }
    }
  }
  wasTouched = touched;
}

// ---------------- 串口 ----------------
static void printHelp() {
  Serial.println("[cmd] help | info | mode <0=PVE|1=PVP> | diff <1-3> | first <0=me|1=ai>");
  Serial.println("[cmd] new | undo | move <x> <y> | ai | stats | reset");
  Serial.println("[cmd] sound <0|1> | vol <0-255> | tone <freq>  (no BGM)");
  Serial.println("[tip] move uses 0-based coordinates: x,y = 0..14");
}

static void execCommand(const char *line) {
  char cmd[16] = {0};
  int a = 0, b = 0;
  int n = sscanf(line, "%15s %d %d", cmd, &a, &b);

  if (!strcmp(cmd, "help") || !strcmp(cmd, "?")) { printHelp(); return; }

  if (!strcmp(cmd, "info")) {
    Serial.printf("[info] screen=%d mode=%s diff=%d first=%s turn=%d moves=%d pending=%d\n",
                  (int)screen, mode == Mode::PVE ? "PVE" : "PVP", difficulty,
                  humanFirst ? "me" : "ai", turn, histLen, aiPending ? 1 : 0);
    Serial.printf("[info] human=%d ai=%d wins=%d losses=%d sound=%d bgm=off\n",
                  humanColor, aiColor, wins, losses, soundOn);
    return;
  }

  if (!strcmp(cmd, "mode") && n >= 2) {
    mode = (a == 0) ? Mode::PVE : Mode::PVP;
    newGame();
    Serial.printf("[mode] %s\n", mode == Mode::PVE ? "PVE" : "PVP");
    return;
  }
  if (!strcmp(cmd, "diff") && n >= 2) {
    difficulty = constrain(a, 1, 3);
    Serial.printf("[diff] %d\n", difficulty);
    return;
  }
  if (!strcmp(cmd, "first") && n >= 2) {
    humanFirst = (a == 0);
    Serial.printf("[first] %s\n", humanFirst ? "me" : "ai");
    return;
  }
  if (!strcmp(cmd, "new")) { newGame(); Serial.println("[new] game started"); return; }
  if (!strcmp(cmd, "undo")) { undoMove(); Serial.printf("[undo] moves=%d turn=%d\n", histLen, turn); return; }
  if (!strcmp(cmd, "move") && n >= 3) {
    if (a < 0 || a >= N || b < 0 || b >= N) { Serial.println("[move] out of range 0..14"); return; }
    if (board[b][a] != EMPTY) { Serial.println("[move] occupied"); return; }
    int8_t placed = turn;
    placeStone(a, b, placed);
    Serial.printf("[move] (%d,%d) p=%d moves=%d turn=%d\n", a, b, placed, histLen, turn);
    return;
  }
  if (!strcmp(cmd, "ai")) {
    if (screen == Screen::Play && mode == Mode::PVE) doAiMove();
    else Serial.println("[ai] not in PVE game");
    return;
  }
  if (!strcmp(cmd, "stats")) {
    Serial.printf("[stats] win=%d loss=%d\n", wins, losses);
    return;
  }
  if (!strcmp(cmd, "reset")) { clearStats(); Serial.println("[reset] stats cleared"); return; }

  if (!strcmp(cmd, "sound") && n >= 2) {
    soundOn = a != 0;
    if (!soundOn) M5.Speaker.stop(CH_FX);
    Serial.printf("[sound] %d\n", soundOn);
    return;
  }
  if (!strcmp(cmd, "music") || !strcmp(cmd, "bgm")) {
    Serial.println("[audio] BGM removed; only sound effects remain");
    return;
  }
  if (!strcmp(cmd, "vol") && n >= 2) {
    int v = constrain(a, 0, 255);
    M5.Speaker.setVolume(v);
    Serial.printf("[vol] %d (gain %.0f%%)\n", v, 100.0f * v * v / (255.0f * 255.0f));
    return;
  }
  if (!strcmp(cmd, "tone") && n >= 2) {
    toneFx(a, 600);
    Serial.printf("[tone] %d Hz 600ms\n", a);
    return;
  }

  Serial.printf("[cmd] unknown: %s\n", cmd);
}

static void handleSerial() {
  static char line[80];
  static int len = 0;
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      line[len] = 0;
      if (len) execCommand(line);
      len = 0;
    } else if (len < (int)sizeof(line) - 1) line[len++] = c;
  }
}

// ---------------- 主程序 ----------------
void setup() {
  auto cfg = M5.config();
  cfg.serial_baudrate = 115200;
  cfg.fallback_board = m5gfx::board_t::board_M5CoreP4X;
  M5.begin(cfg);
  M5.Display.setBrightness(175);

  C_BG_TOP   = M5.Display.color565(6, 10, 26);
  C_BG_BOT   = M5.Display.color565(16, 26, 54);
  C_PANEL    = M5.Display.color565(9, 17, 38);
  C_BOARD    = M5.Display.color565(13, 23, 45);
  C_GRID     = M5.Display.color565(42, 72, 112);
  C_STAR     = M5.Display.color565(120, 160, 210);
  C_CYAN     = M5.Display.color565(70, 226, 255);
  C_AMBER    = M5.Display.color565(255, 196, 90);
  C_TEXT     = M5.Display.color565(226, 238, 255);
  C_DIM      = M5.Display.color565(112, 136, 176);
  C_SHADOW   = M5.Display.color565(4, 8, 20);
  C_B_FACE   = M5.Display.color565(18, 30, 52);
  C_B_EDGE   = M5.Display.color565(58, 178, 230);
  C_B_HI     = M5.Display.color565(160, 225, 255);
  C_W_FACE   = M5.Display.color565(238, 246, 255);
  C_W_EDGE   = M5.Display.color565(255, 196, 90);
  C_W_HI     = M5.Display.color565(255, 252, 235);
  C_GLOW     = M5.Display.color565(70, 226, 255);
  C_RED      = M5.Display.color565(255, 110, 125);
  C_GREEN    = M5.Display.color565(90, 240, 160);

  bootAt = millis();
  rngState = 0x9E3779B9u ^ (uint32_t)millis();
  canvas.setPsram(true);
  canvas.createSprite(W, H);
  bg.setPsram(true);
  bg.createSprite(W, H);

  loadStats();
  buildBackdrop();
  clearBoard();

  // M5Unified 音量是平方关系；200 约 62% 增益，避免小音量淹没在功放底噪里
  M5.Speaker.setVolume(200);
  M5.Speaker.stop();

  Serial.printf("[gomoku] ready | %dx%d | board=%d | mode=PVE diff=2\n", W, H, N);
  printHelp();
}

void loop() {
  uint32_t now = millis();
  handleSerial();
  handleTouch();

  if (aiPending && now >= tAiAt) doAiMove();

  updateAudio(now);
  updateParticles();
  updateAnim();
  render(now);
  delay(FRAME_MS);
}
