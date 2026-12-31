<!-- en-overview-added -->
> **English Overview** · *Full Chinese documentation is preserved below.*

# neon-gomoku

Neon Gomoku five-in-a-row board game firmware for **M5Stack CoreP4X (ESP32-P4)**.

- **Hardware / Platform**: M5Stack CoreP4X (ESP32-P4)
- **Author**: [Hebian (`wwhebian-sudo`)](https://github.com/wwhebian-sudo)

---

# NEON GOMOKU · CoreP4X 五子棋

CoreP4X 上的霓虹风 15×15 五子棋：人机三档 AI + 双人对战，无背景音乐。

## 硬件与编译
- M5Stack CoreP4X（ESP32-P4），Arduino 板卡包 `m5stack:esp32` ≥ 3.3.10-a

```bash
arduino-cli compile --fqbn m5stack:esp32:m5stack_corep4x gomoku
arduino-cli upload  --fqbn m5stack:esp32:m5stack_corep4x -p COM8 gomoku
```

## 许可
MIT，见 [LICENSE](LICENSE)。
