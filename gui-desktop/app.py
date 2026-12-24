from __future__ import annotations

import faulthandler
import json
import os
import subprocess
import sys
import tempfile
import threading
import time
import traceback
from pathlib import Path
from typing import Any, Dict, List, Optional

import psutil
from PySide6.QtCore import QSize, Qt, QThread, QUrl, Signal
from PySide6.QtGui import QDesktopServices, QDragEnterEvent, QDropEvent, QFont, QIcon, QPixmap
from PySide6.QtWidgets import (
    QApplication,
    QCheckBox,
    QComboBox,
    QDoubleSpinBox,
    QFileDialog,
    QFrame,
    QGridLayout,
    QHBoxLayout,
    QInputDialog,
    QLabel,
    QLineEdit,
    QMainWindow,
    QMessageBox,
    QPlainTextEdit,
    QProgressBar,
    QPushButton,
    QScrollArea,
    QSpinBox,
    QToolButton,
    QVBoxLayout,
    QWidget,
)

REPO_ROOT = Path(__file__).resolve().parents[1]
PY_ENGINE_DIR = REPO_ROOT / "py-engine"
if str(PY_ENGINE_DIR) not in sys.path:
    sys.path.insert(0, str(PY_ENGINE_DIR))

from mania_renderer.config import RenderConfig  # noqa: E402
from mania_renderer.inspector import (  # noqa: E402
    DEFAULT_OSU_DIR,
    inspect_inputs,
    kill_process_tree,
    list_presets,
    list_skins,
    parse_metric_line,
    parse_progress_line,
    parse_stage_line,
    resolve_osu_root,
    save_preset,
)

CONFIG_PATH = Path(__file__).resolve().parent / "config.json"
CRASH_LOG_PATH = Path(__file__).resolve().parent / "crash.log"


def _install_crash_handlers() -> None:
    try:
        fh = open(CRASH_LOG_PATH, "a", encoding="utf-8")
        faulthandler.enable(file=fh, all_threads=True)
    except Exception:
        pass

    def _excepthook(exc_type: Any, exc_val: Any, exc_tb: Any) -> None:
        tb_txt = "".join(traceback.format_exception(exc_type, exc_val, exc_tb))
        try:
            with open(CRASH_LOG_PATH, "a", encoding="utf-8") as f:
                f.write(f"\n[{time.strftime('%Y-%m-%d %H:%M:%S')}] UNHANDLED EXCEPTION\n{tb_txt}\n")
        except Exception:
            pass
        sys.__excepthook__(exc_type, exc_val, exc_tb)

    sys.excepthook = _excepthook


MINIMAL_DARK_QSS = """
QMainWindow, QWidget {
    background-color: #121316;
    color: #E6E8EE;
    font-family: "Segoe UI", "Inter", "Noto Sans", sans-serif;
    font-size: 13px;
}
QFrame#Card {
    background-color: #1B1D22;
    border: 1px solid #2A2D35;
    border-radius: 10px;
}
QFrame#DropZone {
    background-color: #16181D;
    border: 1px dashed #3A3F4B;
    border-radius: 10px;
}
QFrame#DropZone:hover {
    border-color: #5E81F4;
    background-color: #191C24;
}
QFrame#DropZone[dragging="true"] {
    border: 1px solid #5E81F4;
    background-color: #1C2130;
}
QLabel#SectionTitle {
    color: #8E95A5;
    font-size: 11px;
    font-weight: 700;
    letter-spacing: 0.6px;
}
QLabel#Muted {
    color: #8E95A5;
    font-size: 12px;
}
QLabel#MetaTitle {
    color: #F3F4F6;
    font-size: 17px;
    font-weight: 700;
}
QLabel#MetaSub {
    color: #9CA3B2;
    font-size: 12px;
}
QLabel#StatValue {
    color: #E6E8EE;
    font-size: 14px;
    font-weight: 700;
}
QLabel#StatLabel {
    color: #7D8494;
    font-size: 11px;
}
QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox {
    background-color: #14161A;
    border: 1px solid #2A2D35;
    border-radius: 6px;
    padding: 6px 8px;
    color: #E6E8EE;
    min-height: 20px;
}
QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus {
    border-color: #5E81F4;
}
QComboBox::drop-down {
    border: none;
    width: 22px;
}
QPushButton {
    background-color: #23262E;
    border: 1px solid #2F333D;
    border-radius: 6px;
    padding: 7px 12px;
    color: #E6E8EE;
    font-weight: 600;
}
QPushButton:hover {
    background-color: #2B2F39;
    border-color: #3E4350;
}
QPushButton:disabled {
    background-color: #181A1F;
    color: #565C6B;
    border-color: #23262E;
}
QPushButton#PrimaryBtn {
    background-color: #5E81F4;
    border: 1px solid #5E81F4;
    color: #FFFFFF;
    font-size: 13px;
    font-weight: 700;
    padding: 10px 14px;
    border-radius: 8px;
}
QPushButton#PrimaryBtn:hover {
    background-color: #6F8FF6;
}
QPushButton#StopBtn {
    background-color: #B9383E;
    border: 1px solid #B9383E;
    color: #FFFFFF;
    font-size: 13px;
    font-weight: 700;
    padding: 10px 14px;
    border-radius: 8px;
}
QPushButton#StopBtn:hover {
    background-color: #CC4349;
}
QPushButton#SubtleBtn {
    background-color: #17191E;
    border: 1px solid #2A2D35;
    padding: 5px 9px;
    font-size: 12px;
    color: #B8BFCE;
}
QPushButton#SubtleBtn:hover {
    background-color: #22252D;
    color: #E6E8EE;
}
QToolButton#CollapseToggle {
    background-color: #1B1D22;
    border: 1px solid #2A2D35;
    border-radius: 8px;
    padding: 8px 12px;
    color: #D2D6E0;
    font-weight: 600;
    text-align: left;
}
QToolButton#CollapseToggle:hover {
    background-color: #22252D;
    border-color: #3A3F4B;
}
QProgressBar {
    background-color: #14161A;
    border: 1px solid #2A2D35;
    border-radius: 6px;
    text-align: center;
    height: 18px;
    color: #E6E8EE;
    font-size: 11px;
    font-weight: 600;
}
QProgressBar::chunk {
    background-color: #5E81F4;
    border-radius: 5px;
}
QPlainTextEdit {
    background-color: #14161A;
    border: 1px solid #2A2D35;
    border-radius: 8px;
    color: #B8BFCE;
    padding: 8px;
}
QScrollArea {
    border: none;
    background-color: transparent;
}
QScrollBar:vertical {
    background: #14161A;
    width: 8px;
    border-radius: 4px;
}
QScrollBar::handle:vertical {
    background: #2E323C;
    border-radius: 4px;
    min-height: 24px;
}
QScrollBar::handle:vertical:hover {
    background: #3F4554;
}
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
    height: 0px;
}
QCheckBox {
    spacing: 8px;
    color: #D2D6E0;
}
QCheckBox::indicator {
    width: 15px;
    height: 15px;
    border-radius: 4px;
    border: 1px solid #3A3F4B;
    background-color: #14161A;
}
QCheckBox::indicator:checked {
    background-color: #5E81F4;
    border-color: #5E81F4;
}
"""


def _format_sec(sec: float) -> str:
    s = max(0.0, float(sec))
    mins = int(s // 60)
    rem = s - mins * 60
    return f"{mins:02d}:{rem:04.1f}" if mins > 0 else f"{rem:.2f}s"


def _parse_rate_mbps(val: str, fallback: float) -> float:
    s = (val or "").strip().lower()
    if not s:
        return fallback
    try:
        if s.endswith("m"):
            return float(s[:-1])
        if s.endswith("k"):
            return float(s[:-1]) / 1000.0
        return float(s)
    except ValueError:
        return fallback


def _estimate_size_mb(
    cfg: RenderConfig,
    duration_sec: float,
    rate_mult: float,
    max_seconds: float,
    no_audio: bool,
) -> tuple[float, float]:
    eff_sec = duration_sec / max(0.25, rate_mult) if duration_sec > 0 else 120.0
    if max_seconds > 0:
        eff_sec = min(eff_sec, max_seconds)
    if cfg.rc == "vbr":
        video_mbps = _parse_rate_mbps(cfg.bitrate, 16.0)
    else:
        px_ratio = (cfg.width * cfg.height) / (1920.0 * 1080.0)
        fps_ratio = (max(1, cfg.fps) / 60.0) ** 0.72
        codec_eff = 0.62 if cfg.codec == "av1_nvenc" else (0.75 if cfg.codec == "hevc_nvenc" else 1.0)
        cq_factor = 2.0 ** ((18.0 - cfg.cq) / 6.0)
        video_mbps = 12.0 * px_ratio * fps_ratio * codec_eff * cq_factor
    audio_mbps = 0.0 if no_audio else _parse_rate_mbps(cfg.audio_bitrate, 0.192)
    mb = ((video_mbps + audio_mbps) * eff_sec) / 8.0
    return mb, eff_sec


class InspectWorker(QThread):
    finished_meta = Signal(dict)

    def __init__(
        self,
        replay_path: str,
        map_path: str,
        songs_dir: str,
        offline: bool,
        cancel_event: threading.Event,
    ) -> None:
        super().__init__()
        self.replay_path = replay_path
        self.map_path = map_path
        self.songs_dir = songs_dir
        self.offline = offline
        self.cancel_event = cancel_event

    def run(self) -> None:
        try:
            res = inspect_inputs(
                self.replay_path,
                self.map_path,
                self.songs_dir,
                self.offline,
                REPO_ROOT,
                cancel_event=self.cancel_event,
            )
            if not self.cancel_event.is_set():
                self.finished_meta.emit(res)
        except Exception as exc:
            if not self.cancel_event.is_set():
                self.finished_meta.emit({"ok": False, "error": f"Inspect error: {exc}"})


class RenderWorker(QThread):
    log_line = Signal(str)
    stage_changed = Signal(str)
    progress_updated = Signal(dict)
    finished_all = Signal(bool, list, str)

    def __init__(self, tasks: List[Dict[str, Any]], temp_cfg_path: str) -> None:
        super().__init__()
        self.tasks = tasks
        self.temp_cfg_path = temp_cfg_path
        self._cancelled = False
        self._active_pid: Optional[int] = None

    def cancel(self) -> None:
        self._cancelled = True
        pid = self._active_pid
        if pid is not None:
            kill_process_tree(pid)

    def run(self) -> None:
        results: List[Dict[str, Any]] = []
        creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
        try:
            for idx, task in enumerate(self.tasks):
                if self._cancelled:
                    self.finished_all.emit(False, results, "Cancelled by user.")
                    return

                label = task["name"]
                cmd = task["cmd"]
                out_path = task["out"]
                self.stage_changed.emit(f"[{idx + 1}/{len(self.tasks)}] {label}: Initializing...")
                self.log_line.emit(f"--- {label} ---")

                t0 = time.perf_counter()
                peak_rss = 0
                metrics: Dict[str, str] = {}

                try:
                    proc = subprocess.Popen(
                        cmd,
                        cwd=str(REPO_ROOT),
                        stdout=subprocess.PIPE,
                        stderr=subprocess.STDOUT,
                        text=True,
                        encoding="utf-8",
                        errors="replace",
                        bufsize=1,
                        creationflags=creationflags,
                    )
                except Exception as exc:
                    self.finished_all.emit(False, results, f"Failed to start {label}: {exc}")
                    return

                self._active_pid = proc.pid
                ps_proc: Optional[psutil.Process] = None
                try:
                    ps_proc = psutil.Process(proc.pid)
                except psutil.Error:
                    ps_proc = None

                assert proc.stdout is not None
                for raw in proc.stdout:
                    line = raw.rstrip("\r\n")
                    if not line:
                        continue
                    if ps_proc is not None:
                        try:
                            rss = ps_proc.memory_info().rss
                            for ch in ps_proc.children(recursive=True):
                                try:
                                    rss += ch.memory_info().rss
                                except (psutil.NoSuchProcess, psutil.AccessDenied):
                                    pass
                            if rss > peak_rss:
                                peak_rss = rss
                        except (psutil.NoSuchProcess, psutil.AccessDenied):
                            pass

                    prog = parse_progress_line(line)
                    if prog is not None:
                        prog["engine_name"] = label
                        self.progress_updated.emit(prog)
                        continue

                    stg = parse_stage_line(line)
                    if stg is not None:
                        self.stage_changed.emit(f"[{idx + 1}/{len(self.tasks)}] {label}: Rendering ({stg['total_frames']} frames)")
                        self.log_line.emit(line)
                        continue

                    met = parse_metric_line(line)
                    if met is not None:
                        metrics[met[0]] = met[1]
                    self.log_line.emit(line)

                    if self._cancelled:
                        kill_process_tree(proc.pid)
                        break

                rc = proc.wait()
                wall_sec = time.perf_counter() - t0
                self._active_pid = None

                if self._cancelled:
                    self.finished_all.emit(False, results, "Cancelled cleanly (no orphan FFmpeg).")
                    return

                if rc != 0:
                    self.finished_all.emit(False, results, f"{label} exited with code {rc}.")
                    return

                results.append(
                    {
                        "name": label,
                        "out": out_path,
                        "init_sec": float(metrics.get("init_sec", "0")),
                        "render_sec": float(metrics.get("render_sec", "0")),
                        "wall_sec": round(wall_sec, 2),
                        "avg_fps": float(metrics.get("avg_fps", "0")),
                        "peak_ram_mb": round(peak_rss / (1024.0 * 1024.0), 1),
                    }
                )
            self.finished_all.emit(True, results, "Completed")
        finally:
            try:
                if self.temp_cfg_path and os.path.isfile(self.temp_cfg_path):
                    os.remove(self.temp_cfg_path)
            except Exception:
                pass


ENDING_CATALOG = [
    ("CLEAN & DATA-FIRST", [
        ("n11", "N11: Modular Bento Grid", "★ Default Seimbang • Cocok All-Rounder & Showcase"),
        ("n4", "N4: Minimalist Emerald Telemetry", "Clean Borderless • Strain Map Penuh"),
        ("n2", "N2: osu!lazer Split Glass Cards", "Modern Kaca • Sorot Selisih VS Tengah"),
    ]),
    ("ANALYTICAL / TELEMETRY", [
        ("n9", "N9: Strain Lead & Tug-of-War", "Analisis Teknis • Momentum & Bias Timing"),
        ("n8", "N8: Vinyl Jacket & Studio Delta", "Nuansa Musik & Studio • Lollipop Delta"),
        ("n3", "N3: Esports Matchup VS Bars", "Khusus Head-to-Head Match • 10 Metrik"),
    ]),
    ("BROADCAST & HYPE", [
        ("n7", "N7: Cyber Broadcast + Skill Radar", "Turnamen Esports • Radar 5 Sumbu"),
        ("n12", "N12: Holographic Trading Cards", "Cocok untuk Showcase YouTube & Foil"),
        ("n10", "N10: Fighting Game KO + Upset", "Pertarungan Sengit & Rank Upset"),
        ("n6", "N6: Cinematic Diagonal Split Poster", "Poster Dramatis • Tipografi Raksasa"),
    ]),
    ("COMPACT & CLASSIC", [
        ("n5", "N5: Horizontal Stacked Distribution", "Paling Ringkas untuk Discord • Ratio Bar"),
        ("n1", "N1: Zseiki Arena Dual Cards", "Konsisten HUD Design F Revised"),
    ]),
    ("UTILITY", [
        ("n0", "N0: Off (Tanpa Ending Card)", "Gameplay Saja • Tanpa Layar Hasil"),
    ]),
]


class DropZoneFrame(QFrame):
    files_dropped = Signal(list)

    def __init__(self) -> None:
        super().__init__()
        self.setObjectName("DropZone")
        self.setAcceptDrops(True)

    def dragEnterEvent(self, event: QDragEnterEvent) -> None:
        if event.mimeData().hasUrls():
            self.setProperty("dragging", True)
            self.style().unpolish(self)
            self.style().polish(self)
            event.acceptProposedAction()

    def dragLeaveEvent(self, event: Any) -> None:
        self.setProperty("dragging", False)
        self.style().unpolish(self)
        self.style().polish(self)

    def dropEvent(self, event: QDropEvent) -> None:
        self.setProperty("dragging", False)
        self.style().unpolish(self)
        self.style().polish(self)
        paths = [u.toLocalFile() for u in event.mimeData().urls() if u.toLocalFile()]
        if paths:
            self.files_dropped.emit(paths)


class MavierDesktopApp(QMainWindow):
    def __init__(self) -> None:
        super().__init__()
        self.setWindowTitle("Mavier — Multi-Mode osu! Replay Renderer")
        self.resize(1120, 720)
        self.setMinimumSize(940, 620)
        self.setAcceptDrops(True)

        self._active_workers: set[QThread] = set()
        self._inspect_cancel: Optional[threading.Event] = None
        self._render_worker: Optional[RenderWorker] = None
        self._presets_cache: List[Dict[str, Any]] = []
        self._last_outputs: List[str] = []
        self._last_duration_sec: float = 0.0
        self._last_rate_mult: float = 1.0

        self.replay_path = ""
        self.map_path = ""
        self.skin_path = ""

        self._build_ui()
        self._reload_presets()
        self._load_config()
        self._refresh_skins_combo()
        self._update_size_estimate()

    def _build_ui(self) -> None:
        root = QWidget()
        self.setCentralWidget(root)
        main_layout = QHBoxLayout(root)
        main_layout.setContentsMargins(16, 16, 16, 16)
        main_layout.setSpacing(16)

        # =====================================================================
        # LEFT PANEL (~380px fixed width, minimalist controls + collapsible Advanced)
        # =====================================================================
        left_panel = QWidget()
        left_panel.setFixedWidth(380)
        left_layout = QVBoxLayout(left_panel)
        left_layout.setContentsMargins(0, 0, 0, 0)
        left_layout.setSpacing(12)

        # Header
        hdr = QLabel("MAVIER")
        hdr.setStyleSheet("font-size: 16px; font-weight: 800; letter-spacing: 1.5px; color: #F3F4F6;")
        sub = QLabel("osu!mania • osu!taiko • osu!catch Replay Renderer")
        sub.setObjectName("Muted")
        left_layout.addWidget(hdr)
        left_layout.addWidget(sub)

        # 1. Compact Drag & Drop Zone
        self.drop_zone = DropZoneFrame()
        self.drop_zone.files_dropped.connect(self._handle_dropped_paths)
        dz_lay = QVBoxLayout(self.drop_zone)
        dz_lay.setContentsMargins(14, 14, 14, 14)
        dz_lay.setSpacing(10)

        self.drop_title = QLabel("Drop .osr, .osu, or .osk / Skin here")
        self.drop_title.setAlignment(Qt.AlignCenter)
        self.drop_title.setStyleSheet("font-weight: 600; color: #E6E8EE;")
        self.drop_summary = QLabel("Auto-matches .osu via MD5 from osu! Songs")
        self.drop_summary.setObjectName("Muted")
        self.drop_summary.setAlignment(Qt.AlignCenter)
        self.drop_summary.setWordWrap(True)

        browse_row = QHBoxLayout()
        browse_row.setSpacing(8)
        btn_osr = QPushButton("Replay (.osr)")
        btn_osr.setObjectName("SubtleBtn")
        btn_osr.clicked.connect(self._browse_replay)
        btn_osu = QPushButton("Map (.osu)")
        btn_osu.setObjectName("SubtleBtn")
        btn_osu.clicked.connect(self._browse_map)
        btn_skin = QPushButton("Skin")
        btn_skin.setObjectName("SubtleBtn")
        btn_skin.clicked.connect(self._browse_skin_file)
        browse_row.addWidget(btn_osr)
        browse_row.addWidget(btn_osu)
        browse_row.addWidget(btn_skin)

        dz_lay.addWidget(self.drop_title)
        dz_lay.addWidget(self.drop_summary)
        dz_lay.addLayout(browse_row)
        left_layout.addWidget(self.drop_zone)

        # 2. Core Controls Card (Engine + Preset + Primary Action)
        core_card = QFrame()
        core_card.setObjectName("Card")
        core_lay = QVBoxLayout(core_card)
        core_lay.setContentsMargins(14, 14, 14, 14)
        core_lay.setSpacing(12)

        # Engine selector
        eng_lbl = QLabel("ENGINE")
        eng_lbl.setObjectName("SectionTitle")
        self.engine_combo = QComboBox()
        self.engine_combo.addItem("Go Engine (Async PBO)", "go")
        self.engine_combo.addItem("Python Engine (ModernGL)", "py")
        self.engine_combo.addItem("MercuryC Engine (CUDA + NV12)", "mercuryc")
        self.engine_combo.addItem("Compare All (Go + Python + MercuryC)", "both")
        core_lay.addWidget(eng_lbl)
        core_lay.addWidget(self.engine_combo)

        # Preset selector
        pre_lbl = QLabel("PRESET PROFILE")
        pre_lbl.setObjectName("SectionTitle")
        pre_row = QHBoxLayout()
        pre_row.setSpacing(8)
        self.preset_combo = QComboBox()
        self.preset_combo.currentIndexChanged.connect(self._on_preset_selected)
        btn_save_preset = QPushButton("Save")
        btn_save_preset.setObjectName("SubtleBtn")
        btn_save_preset.clicked.connect(self._save_preset_dialog)
        btn_reset = QPushButton("Reset")
        btn_reset.setObjectName("SubtleBtn")
        btn_reset.clicked.connect(self._reset_defaults)
        pre_row.addWidget(self.preset_combo, 1)
        pre_row.addWidget(btn_save_preset)
        pre_row.addWidget(btn_reset)
        core_lay.addWidget(pre_lbl)
        core_lay.addLayout(pre_row)

        # Primary Action Button (Start / Stop)
        self.btn_action = QPushButton("Start Render")
        self.btn_action.setObjectName("PrimaryBtn")
        self.btn_action.setCursor(Qt.PointingHandCursor)
        self.btn_action.clicked.connect(self._on_primary_action)
        core_lay.addWidget(self.btn_action)

        left_layout.addWidget(core_card)

        # 2b. Explicit Dual Mode (P1 vs P2 — Music Only) + Section Render Card
        self.dual_card = QFrame()
        self.dual_card.setObjectName("Card")
        dual_lay = QVBoxLayout(self.dual_card)
        dual_lay.setContentsMargins(14, 12, 14, 12)
        dual_lay.setSpacing(8)

        dual_hdr = QHBoxLayout()
        dual_title = QLabel("DUAL MODE (P1 vs P2)")
        dual_title.setObjectName("SectionTitle")
        self.chk_dual_mode = QCheckBox("Enable Comparison")
        self.chk_dual_mode.setToolTip("Split-screen P1 vs P2 (Music Only, Zero Hitsounds, Go Engine)")
        self.chk_dual_mode.toggled.connect(self._on_dual_mode_toggled)
        dual_hdr.addWidget(dual_title)
        dual_hdr.addStretch(1)
        dual_hdr.addWidget(self.chk_dual_mode)
        dual_lay.addLayout(dual_hdr)

        self.dual_body = QWidget()
        db_lay = QVBoxLayout(self.dual_body)
        db_lay.setContentsMargins(0, 2, 0, 0)
        db_lay.setSpacing(6)

        r2_row = QHBoxLayout()
        self.replay2_edit = QLineEdit()
        self.replay2_edit.setPlaceholderText("Player 2 Replay (.osr)...")
        btn_r2 = QPushButton("Browse")
        btn_r2.setObjectName("SubtleBtn")
        btn_r2.clicked.connect(self._browse_replay2)
        r2_row.addWidget(self.replay2_edit, 1)
        r2_row.addWidget(btn_r2)
        db_lay.addLayout(r2_row)

        self.skin2_combo = QComboBox()
        self.skin2_combo.addItem("Skin P2: Same as P1", "")
        db_lay.addWidget(self.skin2_combo)

        end_row = QHBoxLayout()
        end_row.setSpacing(6)
        self.ending_design_combo = QComboBox()
        self.ending_design_combo.setIconSize(QSize(72, 40))
        self.ending_design_combo.setMaxVisibleItems(14)
        self._ending_tags: Dict[str, str] = {}
        previews_dir = REPO_ROOT / "assets" / "ending_previews"
        default_idx = 1
        for cat_name, items in ENDING_CATALOG:
            self.ending_design_combo.addItem(f"── {cat_name} ──", None)
            hdr_idx = self.ending_design_combo.count() - 1
            model_item = self.ending_design_combo.model().item(hdr_idx)
            if model_item is not None:
                model_item.setEnabled(False)
            for code, title, tag in items:
                self._ending_tags[code] = tag
                thumb_p = previews_dir / f"{code}.png"
                icon = QIcon(str(thumb_p)) if thumb_p.is_file() else QIcon()
                self.ending_design_combo.addItem(icon, title, code)
                if code == "n11":
                    default_idx = self.ending_design_combo.count() - 1
        self.ending_design_combo.setCurrentIndex(default_idx)
        self.ending_design_combo.currentIndexChanged.connect(self._update_ending_preview)

        self.ending_dur_spin = QDoubleSpinBox()
        self.ending_dur_spin.setRange(0.0, 15.0)
        self.ending_dur_spin.setSingleStep(0.5)
        self.ending_dur_spin.setValue(4.5)
        self.ending_dur_spin.setSuffix(" s")
        end_row.addWidget(self.ending_design_combo, 1)
        end_row.addWidget(self.ending_dur_spin)
        db_lay.addLayout(end_row)

        prev_row = QHBoxLayout()
        prev_row.setSpacing(8)
        self.lbl_ending_thumb = QLabel()
        self.lbl_ending_thumb.setFixedSize(96, 54)
        self.lbl_ending_thumb.setStyleSheet("border: 1px solid #2A3448; border-radius: 6px; background: #0D1018;")
        self.lbl_ending_tag = QLabel()
        self.lbl_ending_tag.setWordWrap(True)
        self.lbl_ending_tag.setStyleSheet("color: #6EE7B7; font-size: 11px;")
        prev_row.addWidget(self.lbl_ending_thumb)
        prev_row.addWidget(self.lbl_ending_tag, 1)
        db_lay.addLayout(prev_row)
        self._update_ending_preview()

        dual_note = QLabel("Music-only audio (all hitsounds disabled) • Go / MercuryC")
        dual_note.setObjectName("Muted")
        db_lay.addWidget(dual_note)
        self.dual_body.setVisible(False)
        dual_lay.addWidget(self.dual_body)

        # Section Render (Start / End MM:SS) + Score Mode
        sec_row = QHBoxLayout()
        sec_row.setSpacing(6)
        self.start_sec_edit = QLineEdit()
        self.start_sec_edit.setPlaceholderText("Start (00:30)")
        self.end_sec_edit = QLineEdit()
        self.end_sec_edit.setPlaceholderText("End (01:45)")
        self.score_mode_combo = QComboBox()
        self.score_mode_combo.addItem("Score: Auto", "auto")
        self.score_mode_combo.addItem("ScoreV1", "v1")
        self.score_mode_combo.addItem("ScoreV2", "v2")
        self.score_mode_combo.addItem("Lazer", "lazer")
        sec_row.addWidget(self.start_sec_edit, 1)
        sec_row.addWidget(self.end_sec_edit, 1)
        sec_row.addWidget(self.score_mode_combo, 1)
        dual_lay.addLayout(sec_row)

        left_layout.addWidget(self.dual_card)

        # 3. Collapsible Advanced Settings (Collapsed by default, internal scrollbar)
        self.adv_toggle = QToolButton()
        self.adv_toggle.setObjectName("CollapseToggle")
        self.adv_toggle.setText("  Advanced Settings")
        self.adv_toggle.setToolButtonStyle(Qt.ToolButtonTextBesideIcon)
        self.adv_toggle.setArrowType(Qt.RightArrow)
        self.adv_toggle.setCheckable(True)
        self.adv_toggle.setChecked(False)
        self.adv_toggle.setSizePolicy(self.btn_action.sizePolicy())
        self.adv_toggle.toggled.connect(self._toggle_advanced)
        left_layout.addWidget(self.adv_toggle)

        self.adv_scroll = QScrollArea()
        self.adv_scroll.setWidgetResizable(True)
        self.adv_scroll.setVisible(False)
        self.adv_scroll.setFrameShape(QFrame.NoFrame)

        adv_inner = QFrame()
        adv_inner.setObjectName("Card")
        adv_lay = QVBoxLayout(adv_inner)
        adv_lay.setContentsMargins(14, 14, 14, 14)
        adv_lay.setSpacing(12)

        self._build_advanced_contents(adv_lay)
        self.adv_scroll.setWidget(adv_inner)
        left_layout.addWidget(self.adv_scroll, 1)

        left_layout.addStretch(0)
        main_layout.addWidget(left_panel)

        # =====================================================================
        # RIGHT PANEL (Flexible width: Metadata Card + Progress & Compact Log)
        # =====================================================================
        right_panel = QWidget()
        right_layout = QVBoxLayout(right_panel)
        right_layout.setContentsMargins(0, 0, 0, 0)
        right_layout.setSpacing(14)

        # 1. Metadata Card
        meta_card = QFrame()
        meta_card.setObjectName("Card")
        meta_lay = QVBoxLayout(meta_card)
        meta_lay.setContentsMargins(18, 16, 18, 16)
        meta_lay.setSpacing(12)

        meta_hdr_row = QHBoxLayout()
        meta_hdr_row.setSpacing(8)
        meta_hdr = QLabel("BEATMAP & REPLAY")
        meta_hdr.setObjectName("SectionTitle")
        self.lbl_mode_badge = QLabel("")
        self.lbl_mode_badge.setVisible(False)
        self.lbl_mode_badge.setStyleSheet(
            "padding: 2px 8px; border-radius: 6px; font-size: 11px; font-weight: 700;"
        )
        meta_hdr_row.addWidget(meta_hdr)
        meta_hdr_row.addStretch(1)
        meta_hdr_row.addWidget(self.lbl_mode_badge)

        self.lbl_title = QLabel("No replay loaded")
        self.lbl_title.setObjectName("MetaTitle")
        self.lbl_title.setWordWrap(True)
        self.lbl_sub = QLabel("Drop a .osr replay on the left to inspect beatmap metadata, Star Rating, and PP.")
        self.lbl_sub.setObjectName("MetaSub")
        self.lbl_sub.setWordWrap(True)

        meta_lay.addLayout(meta_hdr_row)
        meta_lay.addWidget(self.lbl_title)
        meta_lay.addWidget(self.lbl_sub)

        # Clean neutral stat grid
        stat_grid = QGridLayout()
        stat_grid.setSpacing(12)
        self.stat_keymode_title, self.stat_keymode = self._make_stat_cell_pair(stat_grid, 0, 0, "KEYMODE", "--")
        self.stat_mods = self._make_stat_cell(stat_grid, 0, 1, "MODS", "NM")
        self.stat_sr = self._make_stat_cell(stat_grid, 0, 2, "STAR RATING", "--")
        self.stat_pp = self._make_stat_cell(stat_grid, 0, 3, "EST. PP", "--")
        self.stat_acc = self._make_stat_cell(stat_grid, 0, 4, "ACCURACY", "--")
        meta_lay.addLayout(stat_grid)

        right_layout.addWidget(meta_card)

        # 2. Progress & Compact Log Card
        prog_card = QFrame()
        prog_card.setObjectName("Card")
        prog_lay = QVBoxLayout(prog_card)
        prog_lay.setContentsMargins(18, 16, 18, 16)
        prog_lay.setSpacing(12)

        top_prog_row = QHBoxLayout()
        prog_hdr = QLabel("RENDER PROGRESS")
        prog_hdr.setObjectName("SectionTitle")
        self.lbl_stage = QLabel("Idle")
        self.lbl_stage.setObjectName("Muted")
        top_prog_row.addWidget(prog_hdr)
        top_prog_row.addStretch(1)
        top_prog_row.addWidget(self.lbl_stage)
        prog_lay.addLayout(top_prog_row)

        self.progress_bar = QProgressBar()
        self.progress_bar.setRange(0, 100)
        self.progress_bar.setValue(0)
        prog_lay.addWidget(self.progress_bar)

        tele_row = QHBoxLayout()
        tele_row.setSpacing(16)
        self.lbl_frames = QLabel("Frames: --")
        self.lbl_fps = QLabel("FPS: --")
        self.lbl_eta = QLabel("ETA: --")
        for lbl in (self.lbl_frames, self.lbl_fps, self.lbl_eta):
            lbl.setObjectName("Muted")
            tele_row.addWidget(lbl)
        tele_row.addStretch(1)

        self.btn_open_folder = QPushButton("Open Folder")
        self.btn_open_folder.setObjectName("SubtleBtn")
        self.btn_open_folder.setEnabled(False)
        self.btn_open_folder.clicked.connect(self._open_output_folder)
        self.btn_play_video = QPushButton("Play Video")
        self.btn_play_video.setObjectName("SubtleBtn")
        self.btn_play_video.setEnabled(False)
        self.btn_play_video.clicked.connect(self._play_video)
        tele_row.addWidget(self.btn_open_folder)
        tele_row.addWidget(self.btn_play_video)
        prog_lay.addLayout(tele_row)

        log_hdr_row = QHBoxLayout()
        log_hdr = QLabel("CONSOLE LOG")
        log_hdr.setObjectName("SectionTitle")
        btn_clear_log = QPushButton("Clear")
        btn_clear_log.setObjectName("SubtleBtn")
        btn_clear_log.clicked.connect(lambda: self.log_box.clear())
        log_hdr_row.addWidget(log_hdr)
        log_hdr_row.addStretch(1)
        log_hdr_row.addWidget(btn_clear_log)
        prog_lay.addLayout(log_hdr_row)

        self.log_box = QPlainTextEdit()
        self.log_box.setReadOnly(True)
        mono = QFont("Consolas", 9)
        mono.setStyleHint(QFont.Monospace)
        self.log_box.setFont(mono)
        self.log_box.setPlaceholderText("Render telemetry and FFmpeg output will appear here...")
        prog_lay.addWidget(self.log_box, 1)

        right_layout.addWidget(prog_card, 1)
        main_layout.addWidget(right_panel, 1)

    def _make_stat_cell_pair(
        self, grid: QGridLayout, row: int, col: int, title: str, initial: str
    ) -> tuple[QLabel, QLabel]:
        box = QWidget()
        box.setStyleSheet("background-color: #14161A; border: 1px solid #262932; border-radius: 6px;")
        lay = QVBoxLayout(box)
        lay.setContentsMargins(10, 8, 10, 8)
        lay.setSpacing(2)
        t = QLabel(title)
        t.setObjectName("StatLabel")
        t.setStyleSheet("border: none; background: transparent;")
        v = QLabel(initial)
        v.setObjectName("StatValue")
        v.setStyleSheet("border: none; background: transparent;")
        lay.addWidget(t)
        lay.addWidget(v)
        grid.addWidget(box, row, col)
        return t, v

    def _make_stat_cell(self, grid: QGridLayout, row: int, col: int, title: str, initial: str) -> QLabel:
        _, v = self._make_stat_cell_pair(grid, row, col, title, initial)
        return v

    def _add_adv_header(self, layout: QVBoxLayout, text: str) -> None:
        lbl = QLabel(text)
        lbl.setObjectName("SectionTitle")
        lbl.setStyleSheet("padding-top: 6px; color: #8E95A5; font-size: 11px; font-weight: 700;")
        layout.addWidget(lbl)

    def _build_advanced_contents(self, lay: QVBoxLayout) -> None:
        # --- Directories & Skin ---
        self._add_adv_header(lay, "DIRECTORIES & OUTPUT")

        self.osu_dir_edit = QLineEdit(DEFAULT_OSU_DIR)
        self.osu_dir_edit.setPlaceholderText(DEFAULT_OSU_DIR)
        self.osu_dir_edit.editingFinished.connect(lambda: self._apply_osu_root(self.osu_dir_edit.text().strip()))
        lay.addLayout(self._path_row("osu! Dir", self.osu_dir_edit, self._browse_osu_dir))

        self.songs_dir_edit = QLineEdit()
        self.songs_dir_edit.editingFinished.connect(self._trigger_inspect)
        lay.addLayout(self._path_row("Songs", self.songs_dir_edit, self._browse_songs_dir))

        self.skins_dir_edit = QLineEdit()
        self.skins_dir_edit.editingFinished.connect(self._refresh_skins_combo)
        lay.addLayout(self._path_row("Skins", self.skins_dir_edit, self._browse_skins_dir))

        self.skin_combo = QComboBox()
        self.skin_combo.currentIndexChanged.connect(self._on_skin_combo_changed)
        lay.addWidget(self.skin_combo)

        self.out_edit = QLineEdit()
        self.out_edit.setPlaceholderText("Auto output/render.mp4")
        lay.addLayout(self._path_row("Output", self.out_edit, self._browse_output))

        # --- Video & Encoder ---
        self._add_adv_header(lay, "VIDEO & ENCODER")

        self.res_combo = QComboBox()
        self.res_combo.addItem("1280 x 720 (720p)", (1280, 720))
        self.res_combo.addItem("1920 x 1080 (1080p)", (1920, 1080))
        self.res_combo.addItem("2560 x 1440 (1440p)", (2560, 1440))
        self.res_combo.addItem("3840 x 2160 (4K)", (3840, 2160))
        self.res_combo.addItem("Custom", None)
        self.res_combo.setCurrentIndex(1)
        self.res_combo.currentIndexChanged.connect(self._on_res_preset_changed)
        lay.addWidget(self.res_combo)

        wh_row = QHBoxLayout()
        wh_row.setSpacing(8)
        self.width_spin = QSpinBox()
        self.width_spin.setRange(320, 7680)
        self.width_spin.setSingleStep(2)
        self.width_spin.setValue(1920)
        self.width_spin.setPrefix("W ")
        self.height_spin = QSpinBox()
        self.height_spin.setRange(240, 4320)
        self.height_spin.setSingleStep(2)
        self.height_spin.setValue(1080)
        self.height_spin.setPrefix("H ")
        self.fps_spin = QSpinBox()
        self.fps_spin.setRange(24, 480)
        self.fps_spin.setValue(60)
        self.fps_spin.setSuffix(" fps")
        wh_row.addWidget(self.width_spin)
        wh_row.addWidget(self.height_spin)
        wh_row.addWidget(self.fps_spin)
        lay.addLayout(wh_row)

        enc_row = QHBoxLayout()
        enc_row.setSpacing(8)
        self.codec_combo = QComboBox()
        self.codec_combo.addItem("H.264 NVENC", "h264_nvenc")
        self.codec_combo.addItem("HEVC NVENC", "hevc_nvenc")
        self.codec_combo.addItem("AV1 NVENC", "av1_nvenc")
        self.rc_combo = QComboBox()
        self.rc_combo.addItem("CQP", "cqp")
        self.rc_combo.addItem("VBR", "vbr")
        enc_row.addWidget(self.codec_combo, 2)
        enc_row.addWidget(self.rc_combo, 1)
        lay.addLayout(enc_row)

        rate_row = QHBoxLayout()
        rate_row.setSpacing(8)
        self.bitrate_edit = QLineEdit("16M")
        self.bitrate_edit.setPlaceholderText("Bitrate")
        self.maxrate_edit = QLineEdit("24M")
        self.maxrate_edit.setPlaceholderText("Maxrate")
        self.cq_spin = QSpinBox()
        self.cq_spin.setRange(12, 35)
        self.cq_spin.setValue(18)
        self.cq_spin.setPrefix("CQ ")
        rate_row.addWidget(self.bitrate_edit)
        rate_row.addWidget(self.maxrate_edit)
        rate_row.addWidget(self.cq_spin)
        lay.addLayout(rate_row)

        aud_row = QHBoxLayout()
        aud_row.setSpacing(8)
        self.audio_bitrate_combo = QComboBox()
        self.audio_bitrate_combo.addItems(["128k", "192k", "256k", "320k"])
        self.audio_bitrate_combo.setCurrentText("192k")
        self.max_sec_spin = QDoubleSpinBox()
        self.max_sec_spin.setRange(0.0, 3600.0)
        self.max_sec_spin.setValue(0.0)
        self.max_sec_spin.setPrefix("Cap ")
        self.max_sec_spin.setSuffix("s")
        aud_row.addWidget(self.audio_bitrate_combo)
        aud_row.addWidget(self.max_sec_spin)
        lay.addLayout(aud_row)

        self.lbl_size_est = QLabel("Est. size: ~-- MB")
        self.lbl_size_est.setObjectName("Muted")
        lay.addWidget(self.lbl_size_est)

        # --- Visual & Motion Blur ---
        self._add_adv_header(lay, "VISUAL & MOTION BLUR")

        self.chk_mb = QCheckBox("GPU Sub-Frame Motion Blur")
        lay.addWidget(self.chk_mb)

        mb_row = QHBoxLayout()
        mb_row.setSpacing(8)
        self.mb_samples_spin = QSpinBox()
        self.mb_samples_spin.setRange(2, 32)
        self.mb_samples_spin.setValue(8)
        self.mb_samples_spin.setPrefix("Samples ")
        self.mb_intensity_spin = QDoubleSpinBox()
        self.mb_intensity_spin.setRange(0.05, 1.0)
        self.mb_intensity_spin.setSingleStep(0.05)
        self.mb_intensity_spin.setValue(0.35)
        self.mb_intensity_spin.setPrefix("Int ")
        mb_row.addWidget(self.mb_samples_spin)
        mb_row.addWidget(self.mb_intensity_spin)
        lay.addLayout(mb_row)

        pf_row1 = QHBoxLayout()
        pf_row1.setSpacing(8)
        self.scroll_spin = QDoubleSpinBox()
        self.scroll_spin.setRange(1.0, 40.0)
        self.scroll_spin.setSingleStep(0.5)
        self.scroll_spin.setValue(24.0)
        self.scroll_spin.setPrefix("Scroll ")
        self.bg_dim_spin = QDoubleSpinBox()
        self.bg_dim_spin.setRange(0.0, 1.0)
        self.bg_dim_spin.setSingleStep(0.05)
        self.bg_dim_spin.setValue(0.72)
        self.bg_dim_spin.setPrefix("Dim ")
        self.chk_no_bg = QCheckBox("No BG (100%)")
        self.chk_no_bg.toggled.connect(lambda checked: self.bg_dim_spin.setValue(1.0 if checked else (0.72 if self.bg_dim_spin.value() >= 0.999 else self.bg_dim_spin.value())))
        self.bg_dim_spin.valueChanged.connect(lambda v: (self.chk_no_bg.blockSignals(True), self.chk_no_bg.setChecked(v >= 0.999), self.chk_no_bg.blockSignals(False)))
        self.lane_op_spin = QDoubleSpinBox()
        self.lane_op_spin.setRange(0.0, 1.0)
        self.lane_op_spin.setSingleStep(0.05)
        self.lane_op_spin.setValue(0.88)
        self.lane_op_spin.setPrefix("Lane ")
        pf_row1.addWidget(self.scroll_spin)
        pf_row1.addWidget(self.bg_dim_spin)
        pf_row1.addWidget(self.chk_no_bg)
        pf_row1.addWidget(self.lane_op_spin)
        lay.addLayout(pf_row1)

        pf_row2 = QHBoxLayout()
        pf_row2.setSpacing(8)
        self.col_w_spin = QSpinBox()
        self.col_w_spin.setRange(0, 120)
        self.col_w_spin.setValue(0)
        self.col_w_spin.setPrefix("ColW ")
        self.hit_pos_spin = QSpinBox()
        self.hit_pos_spin.setRange(0, 480)
        self.hit_pos_spin.setValue(0)
        self.hit_pos_spin.setPrefix("HitY ")
        self.x_off_spin = QSpinBox()
        self.x_off_spin.setRange(-1200, 1200)
        self.x_off_spin.setValue(0)
        self.x_off_spin.setPrefix("X ")
        pf_row2.addWidget(self.col_w_spin)
        pf_row2.addWidget(self.hit_pos_spin)
        pf_row2.addWidget(self.x_off_spin)
        lay.addLayout(pf_row2)

        self.chk_hit_lighting = QCheckBox("Hit Lighting (off by default)")
        self.chk_hit_lighting.setChecked(False)
        self.chk_upside_down = QCheckBox("Upside-Down Scroll (Upscroll)")
        lay.addWidget(self.chk_hit_lighting)
        lay.addWidget(self.chk_upside_down)

        # --- HUD & Intro ---
        self._add_adv_header(lay, "HUD & INTRO")

        self.intro_dur_spin = QDoubleSpinBox()
        self.intro_dur_spin.setRange(0.0, 15.0)
        self.intro_dur_spin.setSingleStep(0.5)
        self.intro_dur_spin.setValue(4.0)
        self.intro_dur_spin.setPrefix("Intro Card: ")
        self.intro_dur_spin.setSuffix(" s")
        lay.addWidget(self.intro_dur_spin)

        hud_grid = QGridLayout()
        hud_grid.setSpacing(8)
        self.chk_score_acc = QCheckBox("Score & Acc")
        self.chk_score_acc.setChecked(True)
        self.chk_ur_bar = QCheckBox("UR Bar")
        self.chk_ur_bar.setChecked(True)
        self.chk_judge_cnt = QCheckBox("Judgements")
        self.chk_judge_cnt.setChecked(True)
        self.chk_key_overlay = QCheckBox("Key / KPS")
        self.chk_key_overlay.setChecked(True)
        self.chk_hp_bar = QCheckBox("HP Bar")
        self.chk_hp_bar.setChecked(True)
        self.chk_pp_counter = QCheckBox("Live PP & SR")
        self.chk_pp_counter.setChecked(True)
        self.chk_strain_graph = QCheckBox("Strain Graph")
        self.chk_strain_graph.setChecked(True)
        self.chk_early_late = QCheckBox("Early / Late")
        self.chk_early_late.setChecked(True)
        self.chk_lazer_windows = QCheckBox("Lazer Windows")
        self.chk_lazer_windows.setChecked(False)
        self.chk_offline = QCheckBox("Offline Mode")
        self.chk_no_audio = QCheckBox("Mute Audio")
        hud_grid.addWidget(self.chk_score_acc, 0, 0)
        hud_grid.addWidget(self.chk_ur_bar, 0, 1)
        hud_grid.addWidget(self.chk_judge_cnt, 1, 0)
        hud_grid.addWidget(self.chk_key_overlay, 1, 1)
        hud_grid.addWidget(self.chk_hp_bar, 2, 0)
        hud_grid.addWidget(self.chk_pp_counter, 2, 1)
        hud_grid.addWidget(self.chk_strain_graph, 3, 0)
        hud_grid.addWidget(self.chk_early_late, 3, 1)
        hud_grid.addWidget(self.chk_lazer_windows, 4, 0)
        hud_grid.addWidget(self.chk_offline, 4, 1)
        hud_grid.addWidget(self.chk_no_audio, 5, 0)
        lay.addLayout(hud_grid)

        # Connect live file size estimator
        for w in (
            self.width_spin,
            self.height_spin,
            self.fps_spin,
            self.cq_spin,
            self.max_sec_spin,
        ):
            w.valueChanged.connect(self._update_size_estimate)
        for w in (self.codec_combo, self.rc_combo, self.audio_bitrate_combo):
            w.currentIndexChanged.connect(self._update_size_estimate)
        self.bitrate_edit.textChanged.connect(self._update_size_estimate)
        self.chk_no_audio.toggled.connect(self._update_size_estimate)

    def _path_row(self, label: str, edit: QLineEdit, callback: Any) -> QHBoxLayout:
        row = QHBoxLayout()
        row.setSpacing(6)
        lbl = QLabel(label)
        lbl.setFixedWidth(54)
        lbl.setObjectName("Muted")
        btn = QPushButton("...")
        btn.setObjectName("SubtleBtn")
        btn.setFixedWidth(34)
        btn.clicked.connect(callback)
        row.addWidget(lbl)
        row.addWidget(edit, 1)
        row.addWidget(btn)
        return row

    def _toggle_advanced(self, expanded: bool) -> None:
        self.adv_toggle.setArrowType(Qt.DownArrow if expanded else Qt.RightArrow)
        self.adv_scroll.setVisible(expanded)

    # -------------------------------------------------------------------------
    # Config & Presets
    # -------------------------------------------------------------------------
    def _collect_render_config(self) -> RenderConfig:
        cfg = RenderConfig(
            width=self.width_spin.value(),
            height=self.height_spin.value(),
            fps=self.fps_spin.value(),
            codec=str(self.codec_combo.currentData() or "h264_nvenc"),
            rc=str(self.rc_combo.currentData() or "cqp"),
            bitrate=self.bitrate_edit.text().strip() or "16M",
            maxrate=self.maxrate_edit.text().strip() or "24M",
            cq=self.cq_spin.value(),
            audio_bitrate=self.audio_bitrate_combo.currentText() or "192k",
            mb_enabled=self.chk_mb.isChecked(),
            mb_samples=self.mb_samples_spin.value(),
            mb_intensity=self.mb_intensity_spin.value(),
            scroll_speed=self.scroll_spin.value(),
            bg_dim=self.bg_dim_spin.value(),
            lane_opacity=self.lane_op_spin.value(),
            col_width_override=self.col_w_spin.value(),
            hit_pos_override=self.hit_pos_spin.value(),
            playfield_x_offset=self.x_off_spin.value(),
            upside_down=self.chk_upside_down.isChecked(),
            hit_lighting=self.chk_hit_lighting.isChecked(),
            lazer_windows=self.chk_lazer_windows.isChecked(),
            intro_duration=self.intro_dur_spin.value(),
            ending_duration=self.ending_dur_spin.value(),
            ending_design=str(self.ending_design_combo.currentData() or "n11"),
            show_ur_bar=self.chk_ur_bar.isChecked(),
            show_judgement_counter=self.chk_judge_cnt.isChecked(),
            show_early_late=self.chk_early_late.isChecked(),
            show_key_overlay=self.chk_key_overlay.isChecked(),
            show_hp_bar=self.chk_hp_bar.isChecked(),
            show_score_acc=self.chk_score_acc.isChecked(),
            show_pp_counter=self.chk_pp_counter.isChecked(),
            show_strain_graph=self.chk_strain_graph.isChecked(),
        )
        cfg.clamp()
        return cfg

    def _apply_render_config(self, cfg: RenderConfig) -> None:
        self.width_spin.setValue(cfg.width)
        self.height_spin.setValue(cfg.height)
        self.fps_spin.setValue(cfg.fps)
        for i in range(self.codec_combo.count()):
            if self.codec_combo.itemData(i) == cfg.codec:
                self.codec_combo.setCurrentIndex(i)
                break
        for i in range(self.rc_combo.count()):
            if self.rc_combo.itemData(i) == cfg.rc:
                self.rc_combo.setCurrentIndex(i)
                break
        self.bitrate_edit.setText(cfg.bitrate)
        self.maxrate_edit.setText(cfg.maxrate)
        self.cq_spin.setValue(cfg.cq)
        idx_ab = self.audio_bitrate_combo.findText(cfg.audio_bitrate)
        if idx_ab >= 0:
            self.audio_bitrate_combo.setCurrentIndex(idx_ab)
        self.chk_mb.setChecked(cfg.mb_enabled)
        self.mb_samples_spin.setValue(cfg.mb_samples)
        self.mb_intensity_spin.setValue(cfg.mb_intensity)
        self.scroll_spin.setValue(cfg.scroll_speed)
        self.bg_dim_spin.setValue(cfg.bg_dim)
        self.lane_op_spin.setValue(cfg.lane_opacity)
        self.col_w_spin.setValue(cfg.col_width_override)
        self.hit_pos_spin.setValue(cfg.hit_pos_override)
        self.x_off_spin.setValue(cfg.playfield_x_offset)
        self.chk_upside_down.setChecked(cfg.upside_down)
        self.chk_hit_lighting.setChecked(cfg.hit_lighting)
        self.chk_lazer_windows.setChecked(cfg.lazer_windows)
        self.intro_dur_spin.setValue(cfg.intro_duration)
        self.ending_dur_spin.setValue(cfg.ending_duration)
        for i in range(self.ending_design_combo.count()):
            if self.ending_design_combo.itemData(i) == cfg.ending_design:
                self.ending_design_combo.setCurrentIndex(i)
                break
        self.chk_ur_bar.setChecked(cfg.show_ur_bar)
        self.chk_judge_cnt.setChecked(cfg.show_judgement_counter)
        self.chk_early_late.setChecked(cfg.show_early_late)
        self.chk_key_overlay.setChecked(cfg.show_key_overlay)
        self.chk_hp_bar.setChecked(cfg.show_hp_bar)
        self.chk_score_acc.setChecked(cfg.show_score_acc)
        self.chk_pp_counter.setChecked(cfg.show_pp_counter)
        self.chk_strain_graph.setChecked(cfg.show_strain_graph)
        self._update_size_estimate()

    def _reload_presets(self) -> None:
        self._presets_cache = list_presets()
        self.preset_combo.blockSignals(True)
        self.preset_combo.clear()
        self.preset_combo.addItem("Default", None)
        for p in self._presets_cache:
            self.preset_combo.addItem(p["name"], p["config"])
        self.preset_combo.blockSignals(False)

    def _on_preset_selected(self, idx: int) -> None:
        data = self.preset_combo.itemData(idx)
        cfg = RenderConfig()
        if isinstance(data, dict):
            cfg.apply_dict(data)
            cfg.clamp()
        self._apply_render_config(cfg)

    def _save_preset_dialog(self) -> None:
        name, ok = QInputDialog.getText(self, "Save Preset", "Preset name:")
        if ok and name.strip():
            cfg = self._collect_render_config()
            save_preset(name.strip(), cfg.to_dict())
            self._reload_presets()
            idx = self.preset_combo.findText(name.strip())
            if idx >= 0:
                self.preset_combo.setCurrentIndex(idx)
            self._append_log(f"[Preset] Saved '{name.strip()}' to presets/")

    def _reset_defaults(self) -> None:
        self.preset_combo.setCurrentIndex(0)
        self._apply_render_config(RenderConfig())
        self._append_log("[Preset] Reset render settings to defaults (Hit Lighting: Off).")

    def _on_res_preset_changed(self, idx: int) -> None:
        val = self.res_combo.itemData(idx)
        if isinstance(val, tuple):
            self.width_spin.setValue(val[0])
            self.height_spin.setValue(val[1])

    def _update_size_estimate(self) -> None:
        cfg = self._collect_render_config()
        mb, eff_sec = _estimate_size_mb(
            cfg,
            self._last_duration_sec,
            self._last_rate_mult,
            self.max_sec_spin.value(),
            self.chk_no_audio.isChecked(),
        )
        self.lbl_size_est.setText(f"Est. size: ~{mb:.1f} MB ({_format_sec(eff_sec)})")

    def _load_config(self) -> None:
        resolved = resolve_osu_root("")
        data: Dict[str, Any] = {}
        if CONFIG_PATH.is_file():
            try:
                data = json.loads(CONFIG_PATH.read_text(encoding="utf-8"))
            except Exception:
                data = {}
        osu_root = data.get("osu_dir") or resolved["osu_dir"]
        res = resolve_osu_root(osu_root)
        self.osu_dir_edit.setText(res["osu_dir"])
        self.songs_dir_edit.setText(data.get("songs_dir") or res["songs_dir"])
        self.skins_dir_edit.setText(data.get("skins_dir") or res["skins_dir"])
        self.skin_path = data.get("skin_path", "")

        eng = data.get("engine", "go")
        for i in range(self.engine_combo.count()):
            if self.engine_combo.itemData(i) == eng:
                self.engine_combo.setCurrentIndex(i)
                break
        if isinstance(data.get("profile"), dict):
            cfg = RenderConfig()
            cfg.apply_dict(data["profile"])
            cfg.clamp()
            self._apply_render_config(cfg)

    def _save_config(self) -> None:
        payload = {
            "engine": self.engine_combo.currentData(),
            "osu_dir": self.osu_dir_edit.text().strip(),
            "songs_dir": self.songs_dir_edit.text().strip(),
            "skins_dir": self.skins_dir_edit.text().strip(),
            "skin_path": self.skin_path,
            "profile": self._collect_render_config().to_dict(),
        }
        try:
            CONFIG_PATH.write_text(json.dumps(payload, indent=2), encoding="utf-8")
        except Exception:
            pass

    # -------------------------------------------------------------------------
    # Files, Drag & Drop, Smart MD5 Lookup
    # -------------------------------------------------------------------------
    def _apply_osu_root(self, osu_dir: str) -> None:
        res = resolve_osu_root(osu_dir)
        self.osu_dir_edit.setText(res["osu_dir"])
        if res["songs_dir"]:
            self.songs_dir_edit.setText(res["songs_dir"])
        if res["skins_dir"]:
            self.skins_dir_edit.setText(res["skins_dir"])
            self._refresh_skins_combo()

    def _refresh_skins_combo(self) -> None:
        skins = list_skins(self.skins_dir_edit.text().strip())
        self.skin_combo.blockSignals(True)
        self.skin_combo.clear()
        self.skin_combo.addItem("Skin: Procedural Default", "")
        sel_idx = 0
        for i, s in enumerate(skins, start=1):
            self.skin_combo.addItem(f"Skin: {s['name']}", s["path"])
            if s["path"] == self.skin_path:
                sel_idx = i
        self.skin_combo.setCurrentIndex(sel_idx)
        self.skin_combo.blockSignals(False)
        if hasattr(self, "skin2_combo"):
            cur2 = str(self.skin2_combo.currentData() or "")
            self.skin2_combo.blockSignals(True)
            self.skin2_combo.clear()
            self.skin2_combo.addItem("Skin P2: Same as P1", "")
            sel2 = 0
            for i, s in enumerate(skins, start=1):
                self.skin2_combo.addItem(f"Skin P2: {s['name']}", s["path"])
                if s["path"] == cur2:
                    sel2 = i
            self.skin2_combo.setCurrentIndex(sel2)
            self.skin2_combo.blockSignals(False)

    def _update_ending_preview(self) -> None:
        code = str(self.ending_design_combo.currentData() or "n11")
        thumb_p = REPO_ROOT / "assets" / "ending_previews" / f"{code}.png"
        if thumb_p.is_file():
            pix = QPixmap(str(thumb_p)).scaled(96, 54, Qt.KeepAspectRatio, Qt.SmoothTransformation)
            self.lbl_ending_thumb.setPixmap(pix)
        else:
            self.lbl_ending_thumb.clear()
        self.lbl_ending_tag.setText(self._ending_tags.get(code, ""))

    def _on_dual_mode_toggled(self, checked: bool) -> None:
        self.dual_body.setVisible(checked)
        if checked:
            cur_eng = str(self.engine_combo.currentData() or "go")
            if cur_eng not in ("go", "mercuryc"):
                idx = self.engine_combo.findData("mercuryc")
                if idx < 0:
                    idx = self.engine_combo.findData("go")
                if idx >= 0:
                    self.engine_combo.setCurrentIndex(idx)

    def _browse_replay2(self) -> None:
        init_d = str(Path(self.replay_path).parent) if self.replay_path else self.osu_dir_edit.text().strip()
        p, _ = QFileDialog.getOpenFileName(
            self, "Select Player 2 Replay (.osr)", init_d, "osu! Replay (*.osr);;All Files (*.*)"
        )
        if p:
            self.replay2_edit.setText(p)

    def _on_skin_combo_changed(self, idx: int) -> None:
        p = str(self.skin_combo.itemData(idx) or "")
        self.skin_path = p
        self._update_drop_summary()

    def _update_drop_summary(self) -> None:
        parts: List[str] = []
        if self.replay_path:
            parts.append(f"Replay: {Path(self.replay_path).name}")
        if self.map_path:
            parts.append(f"Map: {Path(self.map_path).name}")
        if self.skin_path:
            parts.append(f"Skin: {Path(self.skin_path).name}")
        if parts:
            self.drop_title.setText("Loaded Inputs")
            self.drop_summary.setText("  |  ".join(parts))
        else:
            self.drop_title.setText("Drop .osr, .osu, or .osk / Skin here")
            self.drop_summary.setText("Auto-matches .osu via MD5 from osu! Songs")

    def dragEnterEvent(self, event: QDragEnterEvent) -> None:
        if event.mimeData().hasUrls():
            event.acceptProposedAction()

    def dropEvent(self, event: QDropEvent) -> None:
        paths = [u.toLocalFile() for u in event.mimeData().urls() if u.toLocalFile()]
        if paths:
            self._handle_dropped_paths(paths)

    def _handle_dropped_paths(self, paths: List[str]) -> None:
        dropped_replay = False
        dropped_map = False
        for p in paths:
            low = p.lower()
            if low.endswith(".osr"):
                self.replay_path = p
                dropped_replay = True
            elif low.endswith(".osu"):
                self.map_path = p
                dropped_map = True
            elif low.endswith(".osk") or low.endswith(".zip") or os.path.isdir(p):
                self.skin_path = p
        if dropped_replay and not dropped_map:
            self.map_path = ""
        self._update_drop_summary()
        if dropped_replay or dropped_map:
            self.lbl_title.setText("Inspecting replay...")
            self.lbl_sub.setText("Matching beatmap via MD5 in osu! Songs...")
            self._trigger_inspect()

    def _browse_osu_dir(self) -> None:
        d = QFileDialog.getExistingDirectory(self, "Select osu! Root Directory", self.osu_dir_edit.text() or DEFAULT_OSU_DIR)
        if d:
            self._apply_osu_root(d)

    def _browse_songs_dir(self) -> None:
        d = QFileDialog.getExistingDirectory(self, "Select Songs Directory", self.songs_dir_edit.text())
        if d:
            self.songs_dir_edit.setText(d)
            self._trigger_inspect()

    def _browse_skins_dir(self) -> None:
        d = QFileDialog.getExistingDirectory(self, "Select Skins Directory", self.skins_dir_edit.text())
        if d:
            self.skins_dir_edit.setText(d)
            self._refresh_skins_combo()

    def _browse_replay(self) -> None:
        replays_dir = str(Path(self.osu_dir_edit.text().strip() or DEFAULT_OSU_DIR) / "Replays")
        f, _ = QFileDialog.getOpenFileName(self, "Select Replay (.osr)", replays_dir, "osu! Replay (*.osr)")
        if f:
            self.replay_path = f
            self.map_path = ""
            self._update_drop_summary()
            self.lbl_title.setText("Inspecting replay...")
            self.lbl_sub.setText("Matching beatmap via MD5 in osu! Songs...")
            self._trigger_inspect()

    def _browse_map(self) -> None:
        f, _ = QFileDialog.getOpenFileName(self, "Select Beatmap (.osu)", self.songs_dir_edit.text(), "osu! Beatmap (*.osu)")
        if f:
            self.map_path = f
            self._update_drop_summary()
            self._trigger_inspect()

    def _browse_skin_file(self) -> None:
        f, _ = QFileDialog.getOpenFileName(self, "Select Skin (.osk)", self.skins_dir_edit.text(), "osu! Skin (*.osk *.zip)")
        if f:
            self.skin_path = f
            self._update_drop_summary()

    def _browse_output(self) -> None:
        f, _ = QFileDialog.getSaveFileName(self, "Save Output Video", str(REPO_ROOT / "output" / "render.mp4"), "MP4 Video (*.mp4)")
        if f:
            self.out_edit.setText(f)

    def _trigger_inspect(self) -> None:
        if not self.replay_path and not self.map_path:
            return
        if self._inspect_cancel is not None:
            self._inspect_cancel.set()
        cancel_ev = threading.Event()
        self._inspect_cancel = cancel_ev

        worker = InspectWorker(
            self.replay_path,
            self.map_path,
            self.songs_dir_edit.text().strip(),
            self.chk_offline.isChecked(),
            cancel_ev,
        )
        self._active_workers.add(worker)
        worker.finished_meta.connect(self._on_inspect_done)
        worker.finished.connect(lambda w=worker: self._cleanup_worker(w))
        worker.start()

    def _cleanup_worker(self, worker: QThread) -> None:
        self._active_workers.discard(worker)
        worker.deleteLater()

    def _on_inspect_done(self, meta: Dict[str, Any]) -> None:
        if meta.get("auto_matched_map"):
            self.map_path = meta["auto_matched_map"]
            self._update_drop_summary()
            self._append_log(f"[MD5 Lookup] Matched {Path(self.map_path).name}")

        if not meta.get("ok"):
            err = meta.get("error", "")
            self.lbl_mode_badge.setVisible(False)
            self.lbl_title.setText("Beatmap not matched")
            self.lbl_sub.setText(err or "Please select the matching .osu file manually.")
            if err:
                self._append_log(f"[Inspect] {err}")
            return

        mode = int(meta.get("mode") if meta.get("mode") is not None else 3)
        mode_name = str(
            meta.get("mode_name")
            or {0: "osu!standard", 1: "osu!taiko", 2: "osu!catch", 3: "osu!mania"}.get(mode, f"mode-{mode}")
        )
        if mode == 1:
            badge_qss = (
                "background-color: rgba(245, 158, 11, 0.20); border: 1px solid rgba(251, 191, 36, 0.55); "
                "color: #FDE68A; padding: 2px 9px; border-radius: 6px; font-size: 11px; font-weight: 700;"
            )
        elif mode == 2:
            badge_qss = (
                "background-color: rgba(16, 185, 129, 0.20); border: 1px solid rgba(52, 211, 153, 0.55); "
                "color: #A7F3D0; padding: 2px 9px; border-radius: 6px; font-size: 11px; font-weight: 700;"
            )
        else:
            badge_qss = (
                "background-color: rgba(99, 102, 241, 0.22); border: 1px solid rgba(129, 140, 248, 0.55); "
                "color: #C7D2FE; padding: 2px 9px; border-radius: 6px; font-size: 11px; font-weight: 700;"
            )
        self.lbl_mode_badge.setText(mode_name)
        self.lbl_mode_badge.setStyleSheet(badge_qss)
        self.lbl_mode_badge.setVisible(True)

        title = meta.get("title_unicode") or "Unknown Map"
        artist = meta.get("artist_unicode") or "Unknown Artist"
        version = meta.get("version") or ""
        creator = meta.get("creator") or ""
        prof = meta.get("player_profile") or {}
        player_tag = meta.get("player_name") or ""
        if prof.get("global_rank"):
            player_tag += f" (#{int(prof['global_rank']):,}"
            if prof.get("country_code"):
                player_tag += f" {prof['country_code']}"
            player_tag += ")"
        elif prof.get("country_code"):
            player_tag += f" [{prof['country_code']}]"
        self.lbl_title.setText(title)
        sub_txt = f"{artist}  •  [{version}]  •  Mapped by {creator}"
        if player_tag:
            sub_txt += f"  •  {player_tag}"
        self.lbl_sub.setText(sub_txt)

        if mode == 1:
            self.stat_keymode_title.setText("RULESET")
            self.stat_keymode.setText("TAIKO")
        elif mode == 2:
            self.stat_keymode_title.setText("RULESET")
            self.stat_keymode.setText("CATCH")
        else:
            self.stat_keymode_title.setText("KEYMODE")
            kc = meta.get("key_count", 0)
            self.stat_keymode.setText(f"{kc}K" if kc else "--")
        badges = meta.get("mod_badges") or []
        self.stat_mods.setText(" ".join(badges) if badges else "NM")
        sr = float(meta.get("star_rating") or 0.0)
        pp = float(meta.get("pp_achieved") or 0.0)
        acc = float(meta.get("accuracy") or 0.0)
        self.stat_sr.setText(f"{sr:.2f} ★" if sr > 0 else "--")
        self.stat_pp.setText(f"{pp:.0f} pp" if pp > 0 else "--")
        self.stat_acc.setText(f"{acc:.2f}%" if meta.get("has_replay") else "--")

        self._last_duration_sec = float(meta.get("duration_sec") or 0.0)
        self._last_rate_mult = float(meta.get("rate_multiplier") or 1.0)
        self._update_size_estimate()

    # -------------------------------------------------------------------------
    # Render Execution & Cancellation
    # -------------------------------------------------------------------------
    def _on_primary_action(self) -> None:
        if self._render_worker is not None and self._render_worker.isRunning():
            self._render_worker.cancel()
            self.lbl_stage.setText("Stopping...")
            self.btn_action.setEnabled(False)
            return
        self._start_render()

    def _build_engine_cmd(self, engine_key: str, out_path: str, cfg_path: str) -> List[str]:
        common = [
            "--config", cfg_path,
            "--map", self.map_path,
            "--replay", self.replay_path,
            "--out", out_path,
        ]
        if self.skin_path:
            common.extend(["--skin", self.skin_path])
        if hasattr(self, "chk_dual_mode") and self.chk_dual_mode.isChecked():
            r2 = self.replay2_edit.text().strip()
            if r2 and engine_key in ("go", "mercuryc"):
                common.extend(["--replay2", r2])
                s2 = str(self.skin2_combo.currentData() or "")
                if s2:
                    common.extend(["--skin2", s2])
        s_start = self.start_sec_edit.text().strip() if hasattr(self, "start_sec_edit") else ""
        s_end = self.end_sec_edit.text().strip() if hasattr(self, "end_sec_edit") else ""
        if s_start:
            common.extend(["--start-seconds", s_start])
        if s_end:
            common.extend(["--end-seconds", s_end])
        sm = str(self.score_mode_combo.currentData() or "auto") if hasattr(self, "score_mode_combo") else "auto"
        if sm and sm != "auto":
            common.extend(["--score-mode", sm])
        if self.max_sec_spin.value() > 0:
            common.extend(["--max-seconds", f"{self.max_sec_spin.value():.1f}"])
        if self.chk_offline.isChecked():
            common.append("--offline")
        if self.chk_no_audio.isChecked():
            common.append("--no-audio")

        if engine_key == "go":
            return [str(REPO_ROOT / "go-engine" / "go-engine.exe"), *common]
        if engine_key == "mercuryc":
            return [str(REPO_ROOT / "mercuryc-engine" / "mercuryc-engine.exe"), *common]
        py_exe = REPO_ROOT / "py-engine" / ".venv" / "Scripts" / "python.exe"
        if not py_exe.exists():
            py_exe = Path(sys.executable)
        return [str(py_exe), str(REPO_ROOT / "py-engine" / "main.py"), *common]

    def _start_render(self) -> None:
        if not self.map_path or not os.path.isfile(self.map_path):
            QMessageBox.warning(self, "Missing Beatmap", "Please drop or select a valid .osu beatmap file.")
            return
        if not self.replay_path or not os.path.isfile(self.replay_path):
            QMessageBox.warning(self, "Missing Replay", "Please drop or select a valid .osr replay file.")
            return
        if self.chk_dual_mode.isChecked():
            r2 = self.replay2_edit.text().strip()
            if not r2 or not os.path.isfile(r2):
                QMessageBox.warning(self, "Missing Player 2 Replay", "Please select a valid Player 2 .osr replay file for Dual Mode.")
                return

        self._save_config()
        cfg = self._collect_render_config()
        tmp = tempfile.NamedTemporaryFile(
            mode="w", suffix=".json", prefix="mavier_gui_cfg_", delete=False, encoding="utf-8"
        )
        json.dump(cfg.to_dict(), tmp, indent=2)
        tmp.close()

        out_base = self.out_edit.text().strip() or str(REPO_ROOT / "output" / f"mavier_{int(time.time())}.mp4")
        out_obj = Path(out_base)
        out_obj.parent.mkdir(parents=True, exist_ok=True)

        eng = str(self.engine_combo.currentData() or "go")
        tasks: List[Dict[str, Any]] = []
        if eng == "both":
            go_out = str(out_obj.with_name(out_obj.stem + "_go.mp4"))
            py_out = str(out_obj.with_name(out_obj.stem + "_py.mp4"))
            mc_out = str(out_obj.with_name(out_obj.stem + "_mercuryc.mp4"))
            tasks.append({"name": "Go Engine", "cmd": self._build_engine_cmd("go", go_out, tmp.name), "out": go_out})
            tasks.append({"name": "Python Engine", "cmd": self._build_engine_cmd("py", py_out, tmp.name), "out": py_out})
            mc_exe = REPO_ROOT / "mercuryc-engine" / "mercuryc-engine.exe"
            if mc_exe.is_file():
                tasks.append({"name": "MercuryC Engine", "cmd": self._build_engine_cmd("mercuryc", mc_out, tmp.name), "out": mc_out})
        elif eng == "go":
            tasks.append({"name": "Go Engine", "cmd": self._build_engine_cmd("go", out_base, tmp.name), "out": out_base})
        elif eng == "mercuryc":
            tasks.append({"name": "MercuryC Engine", "cmd": self._build_engine_cmd("mercuryc", out_base, tmp.name), "out": out_base})
        else:
            tasks.append({"name": "Python Engine", "cmd": self._build_engine_cmd("py", out_base, tmp.name), "out": out_base})

        self._last_outputs = [t["out"] for t in tasks]
        self.log_box.clear()
        self.progress_bar.setValue(0)
        self.lbl_stage.setText("Starting...")
        self.btn_open_folder.setEnabled(False)
        self.btn_play_video.setEnabled(False)
        self.btn_action.setText("Stop Render")
        self.btn_action.setObjectName("StopBtn")
        self.btn_action.style().unpolish(self.btn_action)
        self.btn_action.style().polish(self.btn_action)

        worker = RenderWorker(tasks, tmp.name)
        self._render_worker = worker
        self._active_workers.add(worker)
        worker.log_line.connect(self._append_log)
        worker.stage_changed.connect(self.lbl_stage.setText)
        worker.progress_updated.connect(self._on_progress)
        worker.finished_all.connect(self._on_render_finished)
        worker.finished.connect(lambda w=worker: self._cleanup_worker(w))
        worker.start()

    def _on_progress(self, p: Dict[str, Any]) -> None:
        pct = int(min(100, max(0, p.get("percent", 0))))
        self.progress_bar.setValue(pct)
        self.lbl_frames.setText(f"Frames: {p.get('frame', 0)} / {p.get('total_frames', 0)}")
        self.lbl_fps.setText(f"FPS: {p.get('fps', 0.0):.1f}")
        self.lbl_eta.setText(f"ETA: {_format_sec(p.get('eta', 0.0))}")

    def _on_render_finished(self, ok: bool, results: List[Dict[str, Any]], message: str) -> None:
        self._render_worker = None
        self.btn_action.setEnabled(True)
        self.btn_action.setText("Start Render")
        self.btn_action.setObjectName("PrimaryBtn")
        self.btn_action.style().unpolish(self.btn_action)
        self.btn_action.style().polish(self.btn_action)

        if ok:
            self.progress_bar.setValue(100)
            self.lbl_stage.setText("Completed")
            self.btn_open_folder.setEnabled(True)
            self.btn_play_video.setEnabled(True)
            for r in results:
                self._append_log(
                    f"[Done] {r['name']}: {r['avg_fps']:.1f} fps | {r['wall_sec']:.2f}s wall | {r['peak_ram_mb']:.1f} MB RAM"
                )
        else:
            self.lbl_stage.setText(message)
            self._append_log(f"[Stopped] {message}")

    def _append_log(self, text: str) -> None:
        self.log_box.appendPlainText(text)

    def _open_output_folder(self) -> None:
        if not self._last_outputs:
            return
        folder = str(Path(self._last_outputs[0]).parent)
        if os.path.isdir(folder):
            QDesktopServices.openUrl(QUrl.fromLocalFile(folder))

    def _play_video(self) -> None:
        if not self._last_outputs:
            return
        target = self._last_outputs[0]
        if os.path.isfile(target):
            QDesktopServices.openUrl(QUrl.fromLocalFile(target))

    def closeEvent(self, event: Any) -> None:
        self._save_config()
        if self._inspect_cancel is not None:
            self._inspect_cancel.set()
        if self._render_worker is not None and self._render_worker.isRunning():
            self._render_worker.cancel()
            self._render_worker.wait(2000)
        for w in list(self._active_workers):
            if w.isRunning():
                w.wait(1000)
        event.accept()


def main() -> int:
    _install_crash_handlers()
    app = QApplication(sys.argv)
    app.setStyleSheet(MINIMAL_DARK_QSS)
    win = MavierDesktopApp()
    win.show()
    return app.exec()


if __name__ == "__main__":
    raise SystemExit(main())
