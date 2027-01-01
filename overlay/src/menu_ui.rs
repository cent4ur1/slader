use crate::config::{
    format_hex_rgb, parse_color_text, parse_hex_rgb, OverlayConfig, RgbaColor,
};
use crate::model::{map_label, PlayerSnapshot, RadarSnapshot, SourceMode, BUILT_IN_MAPS};
use crate::options::DataSourceMode;
use crate::renderer::build_box_camera;
use crate::web_source::{http_json_request, parse_http_endpoint, HostingStatus};
use egui::{
    Align, Color32, ComboBox, Context, CornerRadius, DragValue, FontFamily, FontId, Frame, Layout,
    Margin, RichText, ScrollArea, Sense, Slider, Stroke, TextStyle, Ui, Vec2,
};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};

// Exact classic Dear ImGui StyleColorsDark() palette
pub const IMGUI_WINDOW_BG: Color32 = Color32::from_rgb(15, 15, 15);
const IMGUI_CHILD_BG: Color32 = Color32::from_rgb(18, 18, 18);
const IMGUI_TITLE_BG_ACTIVE: Color32 = Color32::from_rgb(41, 74, 122);
const IMGUI_FRAME_BG: Color32 = Color32::from_rgb(27, 43, 66);
const IMGUI_FRAME_BG_HOVER: Color32 = Color32::from_rgb(37, 70, 112);
const IMGUI_FRAME_BG_ACTIVE: Color32 = Color32::from_rgb(46, 93, 150);
const IMGUI_BUTTON: Color32 = Color32::from_rgb(36, 69, 112);
const IMGUI_BUTTON_HOVER: Color32 = Color32::from_rgb(66, 150, 250);
const IMGUI_BUTTON_ACTIVE: Color32 = Color32::from_rgb(15, 135, 250);
const IMGUI_HEADER: Color32 = Color32::from_rgb(32, 59, 92);
const IMGUI_TAB: Color32 = Color32::from_rgb(28, 51, 82);
const IMGUI_TAB_ACTIVE: Color32 = Color32::from_rgb(51, 103, 168);
const IMGUI_BORDER: Color32 = Color32::from_rgb(67, 67, 77);
const IMGUI_TEXT: Color32 = Color32::from_rgb(255, 255, 255);
const IMGUI_TEXT_DISABLED: Color32 = Color32::from_rgb(128, 128, 128);
const IMGUI_LIVE_DOT: Color32 = Color32::from_rgb(76, 217, 100);
const IMGUI_WARN_DOT: Color32 = Color32::from_rgb(240, 181, 107);

const COLOR_PRESETS: [RgbaColor; 10] = [
    RgbaColor::new(239, 115, 121, 255),
    RgbaColor::new(255, 59, 59, 255),
    RgbaColor::new(46, 230, 107, 255),
    RgbaColor::new(99, 237, 193, 255),
    RgbaColor::new(97, 199, 232, 255),
    RgbaColor::new(242, 215, 79, 255),
    RgbaColor::new(255, 156, 81, 255),
    RgbaColor::new(199, 138, 239, 255),
    RgbaColor::new(255, 255, 255, 255),
    RgbaColor::new(231, 240, 242, 255),
];

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum MenuTab {
    Boxes,
    Layers,
    Camera,
    Colors,
    Players,
    Hosting,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum MenuAction {
    Reload,
    Hide,
    Quit,
}

#[derive(Default)]
struct HostingAsyncState {
    lan: Option<HostingStatus>,
    funnel: Option<HostingStatus>,
    lan_msg: String,
    funnel_msg: String,
    busy_lan: bool,
    busy_funnel: bool,
}

pub struct MenuUiState {
    pub active_tab: MenuTab,
    pub roster_search: String,
    pub roster_team_filter: String,
    pub roster_sort: String,
    pub enemy_color_text: String,
    pub team_color_text: String,
    pub name_color_text: String,
    pub lan_password: String,
    pub funnel_password: String,
    hosting: Arc<Mutex<HostingAsyncState>>,
    hosting_loaded: bool,
    last_funnel_poll: Instant,
    style_applied: bool,
}

impl MenuUiState {
    pub fn new(cfg: &OverlayConfig) -> Self {
        Self {
            active_tab: MenuTab::Boxes,
            roster_search: String::new(),
            roster_team_filter: "all".to_string(),
            roster_sort: "name".to_string(),
            enemy_color_text: cfg.box_cfg.color.to_hex_rgba(),
            team_color_text: cfg.box_cfg.teammate_color.to_hex_rgba(),
            name_color_text: cfg.box_cfg.name_color.to_hex_rgba(),
            lan_password: String::new(),
            funnel_password: String::new(),
            hosting: Arc::new(Mutex::new(HostingAsyncState::default())),
            hosting_loaded: false,
            last_funnel_poll: Instant::now(),
            style_applied: false,
        }
    }

    pub fn needs_live_repaint(&self) -> bool {
        if self.active_tab == MenuTab::Players {
            return true;
        }
        if self.active_tab == MenuTab::Hosting {
            let st = self.hosting.lock().unwrap();
            return st.busy_lan || st.busy_funnel || st.funnel.as_ref().map_or(false, |f| f.starting);
        }
        false
    }

    pub fn sync_color_texts(&mut self, cfg: &OverlayConfig) {
        self.enemy_color_text = cfg.box_cfg.color.to_hex_rgba();
        self.team_color_text = cfg.box_cfg.teammate_color.to_hex_rgba();
        self.name_color_text = cfg.box_cfg.name_color.to_hex_rgba();
    }

    fn apply_classic_imgui_style(&mut self, ctx: &Context) {
        if self.style_applied {
            return;
        }
        self.style_applied = true;

        let mut style = (*ctx.style()).clone();
        style.spacing.item_spacing = Vec2::new(6.0, 5.0);
        style.spacing.window_margin = Margin::same(8);
        style.spacing.button_padding = Vec2::new(8.0, 3.0);
        style.spacing.slider_width = 180.0;
        style.spacing.interact_size = Vec2::new(36.0, 20.0);

        style.text_styles = [
            (TextStyle::Heading, FontId::new(14.0, FontFamily::Monospace)),
            (TextStyle::Body, FontId::new(12.5, FontFamily::Monospace)),
            (TextStyle::Monospace, FontId::new(12.0, FontFamily::Monospace)),
            (TextStyle::Button, FontId::new(12.5, FontFamily::Monospace)),
            (TextStyle::Small, FontId::new(11.0, FontFamily::Monospace)),
        ]
        .into();

        let mut visuals = egui::Visuals::dark();
        visuals.override_text_color = Some(IMGUI_TEXT);
        visuals.window_fill = IMGUI_WINDOW_BG;
        visuals.panel_fill = IMGUI_WINDOW_BG;
        visuals.faint_bg_color = IMGUI_CHILD_BG;
        visuals.extreme_bg_color = IMGUI_FRAME_BG;
        visuals.window_corner_radius = CornerRadius::ZERO;
        visuals.menu_corner_radius = CornerRadius::ZERO;
        visuals.window_stroke = Stroke::new(1.0_f32, IMGUI_BORDER);
        visuals.selection.bg_fill = IMGUI_TAB_ACTIVE;
        visuals.selection.stroke = Stroke::new(1.0_f32, IMGUI_BUTTON_HOVER);

        let zero = CornerRadius::ZERO;
        visuals.widgets.noninteractive.bg_fill = IMGUI_CHILD_BG;
        visuals.widgets.noninteractive.weak_bg_fill = IMGUI_CHILD_BG;
        visuals.widgets.noninteractive.bg_stroke = Stroke::new(1.0_f32, IMGUI_BORDER);
        visuals.widgets.noninteractive.fg_stroke = Stroke::new(1.0_f32, IMGUI_TEXT);
        visuals.widgets.noninteractive.corner_radius = zero;

        visuals.widgets.inactive.bg_fill = IMGUI_FRAME_BG;
        visuals.widgets.inactive.weak_bg_fill = IMGUI_BUTTON;
        visuals.widgets.inactive.bg_stroke = Stroke::new(1.0_f32, IMGUI_BORDER);
        visuals.widgets.inactive.fg_stroke = Stroke::new(1.0_f32, IMGUI_TEXT);
        visuals.widgets.inactive.corner_radius = zero;

        visuals.widgets.hovered.bg_fill = IMGUI_FRAME_BG_HOVER;
        visuals.widgets.hovered.weak_bg_fill = IMGUI_BUTTON_HOVER;
        visuals.widgets.hovered.bg_stroke = Stroke::new(1.0_f32, IMGUI_BUTTON_HOVER);
        visuals.widgets.hovered.fg_stroke = Stroke::new(1.0_f32, IMGUI_TEXT);
        visuals.widgets.hovered.corner_radius = zero;

        visuals.widgets.active.bg_fill = IMGUI_FRAME_BG_ACTIVE;
        visuals.widgets.active.weak_bg_fill = IMGUI_BUTTON_ACTIVE;
        visuals.widgets.active.bg_stroke = Stroke::new(1.0_f32, IMGUI_BUTTON_HOVER);
        visuals.widgets.active.fg_stroke = Stroke::new(1.0_f32, IMGUI_TEXT);
        visuals.widgets.active.corner_radius = zero;

        visuals.widgets.open.bg_fill = IMGUI_HEADER;
        visuals.widgets.open.weak_bg_fill = IMGUI_TAB_ACTIVE;
        visuals.widgets.open.bg_stroke = Stroke::new(1.0_f32, IMGUI_BORDER);
        visuals.widgets.open.fg_stroke = Stroke::new(1.0_f32, IMGUI_TEXT);
        visuals.widgets.open.corner_radius = zero;

        style.visuals = visuals;
        ctx.set_style(style);
    }

    fn trigger_hosting_request(&self, target_url: &str, kind: &'static str, post_body: Option<String>) {
        let Some(ep) = parse_http_endpoint(target_url) else {
            let mut st = self.hosting.lock().unwrap();
            if kind == "lan" {
                st.lan_msg = "Hosting control requires an http:// Sladar URL.".to_string();
            } else {
                st.funnel_msg = "Hosting control requires an http:// Sladar URL.".to_string();
            }
            return;
        };
        {
            let mut st = self.hosting.lock().unwrap();
            if kind == "lan" {
                st.busy_lan = true;
            } else {
                st.busy_funnel = true;
            }
        }
        let shared = Arc::clone(&self.hosting);
        let api = if kind == "lan" { "/api/lan" } else { "/api/funnel" };
        thread::spawn(move || {
            let res = http_json_request(&ep, api, post_body.as_deref())
                .and_then(|body| serde_json::from_str::<HostingStatus>(&body).map_err(|_| "Invalid JSON response.".to_string()));
            let mut st = shared.lock().unwrap();
            if kind == "lan" {
                st.busy_lan = false;
                match res {
                    Ok(v) => {
                        st.lan_msg = v.error.clone();
                        st.lan = Some(v);
                    }
                    Err(e) => st.lan_msg = e,
                }
            } else {
                st.busy_funnel = false;
                match res {
                    Ok(v) => {
                        st.funnel_msg = if !v.error.is_empty() {
                            v.error.clone()
                        } else if v.starting {
                            "Starting Tailscale Funnel...".to_string()
                        } else {
                            String::new()
                        };
                        st.funnel = Some(v);
                    }
                    Err(e) => st.funnel_msg = e,
                }
            }
        });
    }

    #[allow(clippy::too_many_arguments)]
    pub fn build(
        &mut self,
        ctx: &Context,
        cfg: &mut OverlayConfig,
        snapshot: &RadarSnapshot,
        status_note: &str,
        capture_hz: u32,
        web_connected: bool,
        web_attempted: bool,
        map_report: &str,
        map_keys: &[String],
        selected_id: &mut Option<u32>,
        target_url: &str,
        hotkey_label: &str,
        overlay_width: f64,
    ) -> (bool, Option<MenuAction>) {
        self.apply_classic_imgui_style(ctx);

        let mut config_changed = false;
        let mut action: Option<MenuAction> = None;

        let is_direct = cfg.source.mode == DataSourceMode::Memory;
        let fresh = (is_direct || web_connected) && matches!(snapshot.source, SourceMode::Live | SourceMode::Demo);
        let (status_label, dot_color) = if snapshot.degraded && fresh {
            (if is_direct { "Degraded (Direct)" } else { "Degraded" }, IMGUI_WARN_DOT)
        } else if fresh && snapshot.source == SourceMode::Live {
            (if is_direct { "Direct Live" } else { "Live" }, IMGUI_LIVE_DOT)
        } else if fresh && snapshot.source == SourceMode::Demo {
            (if is_direct { "Direct Demo" } else { "Demo" }, IMGUI_WARN_DOT)
        } else if !is_direct && !web_connected {
            (if web_attempted { "Reconnecting" } else { "Connecting" }, IMGUI_TEXT_DISABLED)
        } else {
            ("Waiting for CS2", IMGUI_TEXT_DISABLED)
        };

        // Classic flat Dear ImGui Titlebar
        egui::TopBottomPanel::top("imgui_titlebar")
            .frame(
                Frame::new()
                    .fill(IMGUI_TITLE_BG_ACTIVE)
                    .inner_margin(Margin::symmetric(8, 4))
                    .stroke(Stroke::new(1.0_f32, IMGUI_BORDER)),
            )
            .show(ctx, |ui| {
                ui.horizontal(|ui| {
                    ui.label(RichText::new("▼ Sladar Overlay").color(IMGUI_TEXT));
                    ui.separator();
                    ui.colored_label(dot_color, "●");
                    ui.label(status_label);
                    if capture_hz > 0 {
                        ui.colored_label(IMGUI_TEXT_DISABLED, format!("{capture_hz} Hz"));
                    }
                    ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                        if ui.button("Quit").clicked() {
                            action = Some(MenuAction::Quit);
                        }
                        if ui.button("Hide").clicked() {
                            action = Some(MenuAction::Hide);
                        }
                        if ui.button("Reload").clicked() {
                            action = Some(MenuAction::Reload);
                        }
                    });
                });
            });

        // Quickbar + Tab bar
        egui::TopBottomPanel::top("imgui_quickbar")
            .frame(
                Frame::new()
                    .fill(IMGUI_WINDOW_BG)
                    .inner_margin(Margin::symmetric(8, 5)),
            )
            .show(ctx, |ui| {
                ui.horizontal_wrapped(|ui| {
                    let web_active = cfg.source.mode == DataSourceMode::Web;
                    if tab_button(ui, "Web", web_active).clicked() && !web_active {
                        cfg.source.mode = DataSourceMode::Web;
                        config_changed = true;
                    }
                    if tab_button(ui, "Direct Memory", !web_active).clicked() && web_active {
                        cfg.source.mode = DataSourceMode::Memory;
                        config_changed = true;
                    }

                    ui.separator();
                    ui.label("Map");
                    let detected_map = map_report
                        .strip_prefix("map ")
                        .unwrap_or(snapshot.map.as_str());
                    let auto_lbl = if detected_map.is_empty() {
                        "Auto".to_string()
                    } else {
                        format!("Auto · {}", map_label(detected_map))
                    };
                    let selected_lbl = if snapshot.source == SourceMode::Demo {
                        "Mirage".to_string()
                    } else if cfg.radar.map.is_empty() {
                        auto_lbl.clone()
                    } else {
                        map_label(&cfg.radar.map)
                    };
                    ui.add_enabled_ui(cfg.radar.show_radar && snapshot.source != SourceMode::Demo, |ui| {
                        ComboBox::from_id_salt("quick_map_select")
                            .width(120.0)
                            .selected_text(selected_lbl)
                            .show_ui(ui, |ui| {
                                if ui.selectable_value(&mut cfg.radar.map, String::new(), auto_lbl).changed() {
                                    config_changed = true;
                                }
                                let mut all_keys: Vec<String> =
                                    BUILT_IN_MAPS.iter().map(|m| m.key.to_string()).collect();
                                for k in map_keys {
                                    if !all_keys.contains(k) {
                                        all_keys.push(k.clone());
                                    }
                                }
                                all_keys.sort();
                                for k in all_keys {
                                    let lbl = map_label(&k);
                                    if ui.selectable_value(&mut cfg.radar.map, k, lbl).changed() {
                                        config_changed = true;
                                    }
                                }
                            });
                    });

                    if ui.checkbox(&mut cfg.radar.show_radar, "2D Radar").changed() {
                        config_changed = true;
                    }
                    if ui.checkbox(&mut cfg.radar.boxes, "Boxes").changed() {
                        config_changed = true;
                    }
                });

                ui.add_space(4.0);
                // Classic Dear ImGui TabBar
                ui.horizontal(|ui| {
                    ui.spacing_mut().item_spacing.x = 2.0;
                    let tabs = [
                        (MenuTab::Boxes, "Boxes".to_string()),
                        (MenuTab::Layers, "Layers".to_string()),
                        (MenuTab::Camera, "Camera & Display".to_string()),
                        (MenuTab::Colors, "Marker Colors".to_string()),
                        (MenuTab::Players, format!("Players ({})", snapshot.players.len())),
                        (MenuTab::Hosting, "Hosting".to_string()),
                    ];
                    for (tab, label) in tabs {
                        let active = self.active_tab == tab;
                        if tab_button(ui, &label, active).clicked() {
                            self.active_tab = tab;
                            if tab == MenuTab::Hosting && !self.hosting_loaded {
                                self.hosting_loaded = true;
                                self.trigger_hosting_request(target_url, "lan", None);
                                self.trigger_hosting_request(target_url, "funnel", None);
                            }
                        }
                    }
                });
                let rect = ui.available_rect_before_wrap();
                ui.painter().line_segment(
                    [rect.left_top(), rect.right_top()],
                    Stroke::new(2.0_f32, IMGUI_TAB_ACTIVE),
                );
            });

        // Footer bar
        egui::TopBottomPanel::bottom("imgui_footer")
            .frame(
                Frame::new()
                    .fill(IMGUI_WINDOW_BG)
                    .inner_margin(Margin::symmetric(8, 4))
                    .stroke(Stroke::new(1.0_f32, IMGUI_BORDER)),
            )
            .show(ctx, |ui| {
                let box_note = if cfg.radar.boxes
                    && fresh
                    && build_box_camera(snapshot.local_player(), cfg.radar.box_fov, overlay_width).is_none()
                {
                    "Local view angles unavailable; boxes need eye angles."
                } else {
                    ""
                };
                let primary_diag = if !snapshot.diagnostic.is_empty() {
                    snapshot.diagnostic.as_str()
                } else {
                    status_note
                };
                let footer_text = match (primary_diag.is_empty(), box_note.is_empty()) {
                    (false, false) => format!("{primary_diag} · {box_note}"),
                    (false, true) => primary_diag.to_string(),
                    (true, false) => box_note.to_string(),
                    (true, true) => format!("Target: {target_url}"),
                };
                ui.horizontal(|ui| {
                    ui.colored_label(IMGUI_TEXT_DISABLED, footer_text);
                    ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                        ui.colored_label(IMGUI_TEXT_DISABLED, format!("[{hotkey_label}] Toggle Menu"));
                    });
                });
            });

        // Main scrollable content pane
        egui::CentralPanel::default()
            .frame(Frame::new().fill(IMGUI_WINDOW_BG).inner_margin(Margin::same(8)))
            .show(ctx, |ui| {
                ScrollArea::vertical().auto_shrink([false; 2]).show(ui, |ui| match self.active_tab {
                    MenuTab::Boxes => {
                        config_changed |= self.ui_boxes_tab(ui, cfg);
                    }
                    MenuTab::Layers => {
                        config_changed |= self.ui_layers_tab(ui, cfg);
                    }
                    MenuTab::Camera => {
                        config_changed |= self.ui_camera_tab(ui, cfg);
                    }
                    MenuTab::Colors => {
                        config_changed |= self.ui_colors_tab(ui, cfg);
                    }
                    MenuTab::Players => {
                        self.ui_players_tab(ui, cfg, snapshot, selected_id);
                    }
                    MenuTab::Hosting => {
                        self.ui_hosting_tab(ui, target_url);
                    }
                });
            });

        if config_changed {
            cfg.sanitize();
        }
        (config_changed, action)
    }

    fn ui_boxes_tab(&mut self, ui: &mut Ui, cfg: &mut OverlayConfig) -> bool {
        let mut changed = false;

        imgui_section(ui, "Data Source (Web vs Direct Memory)", true, |ui| {
            ui.horizontal(|ui| {
                let web = cfg.source.mode == DataSourceMode::Web;
                if tab_button(ui, "Web (Sladar Server)", web).clicked() && !web {
                    cfg.source.mode = DataSourceMode::Web;
                    changed = true;
                }
                if tab_button(ui, "Direct Memory (CS2)", !web).clicked() && web {
                    cfg.source.mode = DataSourceMode::Memory;
                    changed = true;
                }
            });
            ui.add_enabled_ui(cfg.source.mode == DataSourceMode::Memory, |ui| {
                ui.horizontal(|ui| {
                    ui.label("Direct poll rate");
                    let approx_hz = 1000 / cfg.source.poll_ms.max(1);
                    if ui
                        .add(
                            Slider::new(&mut cfg.source.poll_ms, 2..=50)
                                .suffix(format!(" ms (~{approx_hz} Hz)")),
                        )
                        .changed()
                    {
                        changed = true;
                    }
                });
            });
            let hint = if cfg.source.mode == DataSourceMode::Memory {
                "Reading CS2 directly via Sladar's read-only collector (process_vm_readv + schema resolver) and drawing flat boxes natively via Cairo."
            } else {
                "Streaming snapshots natively from Sladar's loopback HTTP/SSE endpoint into Cairo flat boxes and 2D radar."
            };
            ui.colored_label(IMGUI_TEXT_DISABLED, hint);
        });

        ui.add_space(4.0);
        imgui_section(ui, "Box View", true, |ui| {
            ui.horizontal(|ui| {
                if ui.checkbox(&mut cfg.radar.boxes, "Enable boxes").changed() {
                    changed = true;
                }
                ui.add_space(12.0);
                if ui
                    .checkbox(&mut cfg.box_cfg.show_teammates, "Render teammates")
                    .changed()
                {
                    changed = true;
                }
            });
            ui.horizontal(|ui| {
                ui.label("Camera FOV      ");
                if ui
                    .add(Slider::new(&mut cfg.radar.box_fov, 60..=120).suffix("°"))
                    .changed()
                {
                    changed = true;
                }
            });
            ui.horizontal(|ui| {
                ui.label("Box thickness   ");
                if ui
                    .add(
                        Slider::new(&mut cfg.box_cfg.line_width, 1.0..=4.0)
                            .step_by(0.5)
                            .suffix(" px"),
                    )
                    .changed()
                {
                    changed = true;
                }
            });
            if ui
                .checkbox(&mut cfg.box_cfg.show_crosshair, "Show center crosshair")
                .changed()
            {
                changed = true;
            }
            ui.colored_label(
                IMGUI_TEXT_DISABLED,
                "Perspective flat boxes use your view angles and estimated player dimensions, not wall visibility.",
            );
        });

        ui.add_space(4.0);
        imgui_section(ui, "Enemy Box Colour (RGBA)", true, |ui| {
            if rgba_color_widget(ui, "enemy_box_cp", &mut cfg.box_cfg.color, &mut self.enemy_color_text) {
                changed = true;
            }
        });

        ui.add_space(4.0);
        imgui_section(ui, "Teammate Box Colour (RGBA)", true, |ui| {
            if rgba_color_widget(
                ui,
                "team_box_cp",
                &mut cfg.box_cfg.teammate_color,
                &mut self.team_color_text,
            ) {
                changed = true;
            }
        });

        ui.add_space(4.0);
        imgui_section(ui, "Nametag (Top of Box) & Name Colour (RGBA)", false, |ui| {
            ui.horizontal_wrapped(|ui| {
                changed |= ui.checkbox(&mut cfg.box_cfg.show_name, "Show nametag").changed();
                changed |= ui.checkbox(&mut cfg.box_cfg.show_distance, "Show distance (m)").changed();
                changed |= ui.checkbox(&mut cfg.box_cfg.show_weapon, "Show weapon").changed();
            });
            if rgba_color_widget(ui, "name_cp", &mut cfg.box_cfg.name_color, &mut self.name_color_text) {
                changed = true;
            }
        });

        ui.add_space(4.0);
        imgui_section(ui, "Healthbar", true, |ui| {
            changed |= ui.checkbox(&mut cfg.box_cfg.show_healthbar, "Show healthbar").changed();
            changed |= ui
                .checkbox(&mut cfg.box_cfg.healthbar_copy_box, "Copy box colour for healthbar")
                .changed();
            let hint = if cfg.box_cfg.healthbar_copy_box {
                "Copying enemy / teammate box colour (RGBA) for each player's healthbar."
            } else {
                "Dynamic health colour: Green (100%) -> Yellow (50%) -> Red (1%)."
            };
            ui.colored_label(IMGUI_TEXT_DISABLED, hint);
        });

        changed
    }

    fn ui_layers_tab(&mut self, ui: &mut Ui, cfg: &mut OverlayConfig) -> bool {
        let mut changed = false;
        imgui_section(ui, "Radar & Overlay Layers", true, |ui| {
            egui::Grid::new("layers_grid").num_columns(2).spacing([24.0, 6.0]).show(ui, |ui| {
                changed |= ui.checkbox(&mut cfg.radar.enemies, "Enemies").changed();
                changed |= ui.checkbox(&mut cfg.radar.teammates, "Teammates").changed();
                ui.end_row();
                changed |= ui.checkbox(&mut cfg.radar.cones, "View cones").changed();
                changed |= ui.checkbox(&mut cfg.radar.names, "Names").changed();
                ui.end_row();
                changed |= ui.checkbox(&mut cfg.radar.health, "Health").changed();
                changed |= ui.checkbox(&mut cfg.radar.armor, "Armor").changed();
                ui.end_row();
                changed |= ui.checkbox(&mut cfg.radar.weapons, "Weapons").changed();
                changed |= ui.checkbox(&mut cfg.radar.spotted, "Spotted").changed();
                ui.end_row();
                changed |= ui.checkbox(&mut cfg.radar.grenades, "Grenades").changed();
                changed |= ui.checkbox(&mut cfg.radar.equipment, "Dropped equipment").changed();
                ui.end_row();
                changed |= ui.checkbox(&mut cfg.radar.bomb, "C4").changed();
                ui.end_row();
            });
            ui.add_space(4.0);
            ui.colored_label(
                IMGUI_TEXT_DISABLED,
                "View cones show facing direction only, not ray-traced line of sight.",
            );
        });
        changed
    }

    fn ui_camera_tab(&mut self, ui: &mut Ui, cfg: &mut OverlayConfig) -> bool {
        let mut changed = false;
        imgui_section(ui, "2D Radar Overlay", true, |ui| {
            changed |= ui.checkbox(&mut cfg.radar.show_radar, "Show 2D Radar").changed();
            let show = cfg.radar.show_radar;
            let is_minimap = show && cfg.radar.layout != "fullscreen";
            ui.add_enabled_ui(show, |ui| {
                ui.horizontal(|ui| {
                    ui.label("Radar layout     ");
                    ComboBox::from_id_salt("radar_layout_cb")
                        .selected_text(if cfg.radar.layout == "fullscreen" {
                            "Full-screen"
                        } else {
                            "Corner minimap"
                        })
                        .show_ui(ui, |ui| {
                            changed |= ui
                                .selectable_value(&mut cfg.radar.layout, "minimap".to_string(), "Corner minimap")
                                .changed();
                            changed |= ui
                                .selectable_value(&mut cfg.radar.layout, "fullscreen".to_string(), "Full-screen")
                                .changed();
                        });
                });
            });
            ui.add_enabled_ui(is_minimap, |ui| {
                ui.horizontal(|ui| {
                    ui.label("Minimap corner   ");
                    let lbl = match cfg.radar.minimap_position.as_str() {
                        "top-right" => "Top-right",
                        "bottom-left" => "Bottom-left",
                        "bottom-right" => "Bottom-right",
                        _ => "Top-left",
                    };
                    ComboBox::from_id_salt("minimap_pos_cb")
                        .selected_text(lbl)
                        .show_ui(ui, |ui| {
                            for (val, text) in [
                                ("top-left", "Top-left"),
                                ("top-right", "Top-right"),
                                ("bottom-left", "Bottom-left"),
                                ("bottom-right", "Bottom-right"),
                            ] {
                                changed |= ui
                                    .selectable_value(&mut cfg.radar.minimap_position, val.to_string(), text)
                                    .changed();
                            }
                        });
                });
                ui.horizontal(|ui| {
                    ui.label("Minimap size     ");
                    changed |= ui
                        .add(Slider::new(&mut cfg.radar.minimap_size, 160..=560).step_by(10.0).suffix(" px"))
                        .changed();
                });
                ui.horizontal(|ui| {
                    ui.label("Minimap opacity  ");
                    let mut pct = (cfg.radar.minimap_opacity * 100.0).round() as i32;
                    if ui.add(Slider::new(&mut pct, 0..=100).step_by(5.0).suffix("%")).changed() {
                        cfg.radar.minimap_opacity = pct as f64 / 100.0;
                        changed = true;
                    }
                });
            });
        });

        ui.add_space(4.0);
        imgui_section(ui, "Camera", true, |ui| {
            changed |= ui.checkbox(&mut cfg.radar.rotate, "Rotate with local player").changed();
            changed |= ui.checkbox(&mut cfg.radar.follow, "Center on local player").changed();
            ui.horizontal(|ui| {
                ui.label("Maximum range    ");
                let suffix = if cfg.radar.max_range == 0 {
                    " (Unlimited)".to_string()
                } else {
                    " m".to_string()
                };
                changed |= ui
                    .add(Slider::new(&mut cfg.radar.max_range, 0..=500).step_by(10.0).suffix(suffix))
                    .changed();
            });
            ui.horizontal(|ui| {
                ui.label("Radar zoom       ");
                changed |= ui
                    .add(Slider::new(&mut cfg.radar.zoom, 1.0..=4.0).step_by(0.1).suffix("x"))
                    .changed();
            });
            ui.horizontal(|ui| {
                if ui.button("-").clicked() {
                    cfg.radar.zoom = (cfg.radar.zoom - 0.1).clamp(1.0, 4.0);
                    changed = true;
                }
                if ui.button("+").clicked() {
                    cfg.radar.zoom = (cfg.radar.zoom + 0.1).clamp(1.0, 4.0);
                    changed = true;
                }
                if ui.button("Fit Map").clicked() {
                    cfg.radar.zoom = 1.0;
                    cfg.radar.follow = false;
                    cfg.radar.rotate = false;
                    changed = true;
                }
            });
        });

        ui.add_space(4.0);
        imgui_section(ui, "Display", true, |ui| {
            ui.horizontal(|ui| {
                ui.label("Roster density   ");
                ComboBox::from_id_salt("density_cb")
                    .selected_text(if cfg.radar.density == "compact" {
                        "Compact"
                    } else {
                        "Comfortable"
                    })
                    .show_ui(ui, |ui| {
                        changed |= ui
                            .selectable_value(&mut cfg.radar.density, "comfortable".to_string(), "Comfortable")
                            .changed();
                        changed |= ui
                            .selectable_value(&mut cfg.radar.density, "compact".to_string(), "Compact")
                            .changed();
                    });
            });
            changed |= ui.checkbox(&mut cfg.radar.high_contrast, "High contrast").changed();
            changed |= ui.checkbox(&mut cfg.radar.reduce_motion, "Reduce motion").changed();
            changed |= ui
                .checkbox(&mut cfg.radar.high_refresh, "Continuous high-refresh rendering")
                .changed();
            changed |= ui
                .checkbox(&mut cfg.radar.transparent_background, "Transparent overlay background")
                .changed();
        });

        ui.add_space(4.0);
        imgui_section(ui, "Reset", true, |ui| {
            if ui.button("Reset overlay settings to defaults").clicked() {
                *cfg = OverlayConfig::default();
                self.sync_color_texts(cfg);
                changed = true;
            }
            ui.colored_label(
                IMGUI_TEXT_DISABLED,
                "Resets only the overlay configuration; browser menu settings remain unchanged.",
            );
        });

        changed
    }

    fn ui_colors_tab(&mut self, ui: &mut Ui, cfg: &mut OverlayConfig) -> bool {
        let mut changed = false;
        imgui_section(ui, "2D Radar Marker Colors", true, |ui| {
            changed |= ui
                .checkbox(&mut cfg.radar.competitive_colors, "Competitive teammate colors")
                .changed();
            ui.separator();
            let rows = [
                ("Local", &mut cfg.radar.colors.local),
                ("Teammates", &mut cfg.radar.colors.team),
                ("Enemies", &mut cfg.radar.colors.enemy),
                ("Dead players", &mut cfg.radar.colors.dead),
                ("Unknown team", &mut cfg.radar.colors.unknown),
                ("Equipment", &mut cfg.radar.colors.item),
            ];
            egui::Grid::new("marker_colors_grid").num_columns(3).spacing([10.0, 6.0]).show(ui, |ui| {
                for (label, hex_str) in rows {
                    ui.label(label);
                    let (r, g, b) = parse_hex_rgb(hex_str).unwrap_or((255, 255, 255));
                    let mut c = Color32::from_rgb(r, g, b);
                    if ui.color_edit_button_srgba(&mut c).changed() {
                        *hex_str = format_hex_rgb(c.r(), c.g(), c.b());
                        changed = true;
                    }
                    let resp = ui.add(egui::TextEdit::singleline(hex_str).desired_width(88.0));
                    if resp.lost_focus() {
                        if let Some((nr, ng, nb)) = parse_hex_rgb(hex_str) {
                            *hex_str = format_hex_rgb(nr, ng, nb);
                            changed = true;
                        }
                    }
                    ui.end_row();
                }
            });
        });
        changed
    }

    fn ui_players_tab(
        &mut self,
        ui: &mut Ui,
        _cfg: &OverlayConfig,
        snapshot: &RadarSnapshot,
        selected_id: &mut Option<u32>,
    ) {
        imgui_section(ui, "Detected Players", true, |ui| {
            ui.horizontal(|ui| {
                ui.label("Search");
                ui.add(
                    egui::TextEdit::singleline(&mut self.roster_search)
                        .hint_text("Name or weapon")
                        .desired_width(180.0),
                );
                ComboBox::from_id_salt("roster_team_cb")
                    .width(96.0)
                    .selected_text(match self.roster_team_filter.as_str() {
                        "enemy" => "Enemies",
                        "team" => "Teammates",
                        _ => "All teams",
                    })
                    .show_ui(ui, |ui| {
                        ui.selectable_value(&mut self.roster_team_filter, "all".to_string(), "All teams");
                        ui.selectable_value(&mut self.roster_team_filter, "enemy".to_string(), "Enemies");
                        ui.selectable_value(&mut self.roster_team_filter, "team".to_string(), "Teammates");
                    });
                ComboBox::from_id_salt("roster_sort_cb")
                    .width(96.0)
                    .selected_text(match self.roster_sort.as_str() {
                        "health" => "Sort: HP",
                        "team" => "Sort: Team",
                        _ => "Sort: Name",
                    })
                    .show_ui(ui, |ui| {
                        ui.selectable_value(&mut self.roster_sort, "name".to_string(), "Sort: Name");
                        ui.selectable_value(&mut self.roster_sort, "health".to_string(), "Sort: HP");
                        ui.selectable_value(&mut self.roster_sort, "team".to_string(), "Sort: Team");
                    });
            });

            let q = self.roster_search.trim().to_ascii_lowercase();
            let mut list: Vec<&PlayerSnapshot> = snapshot
                .players
                .iter()
                .filter(|p| {
                    let is_enemy = snapshot.is_enemy(p);
                    let is_team = snapshot.is_teammate(p) || p.local;
                    if self.roster_team_filter == "enemy" && !is_enemy {
                        return false;
                    }
                    if self.roster_team_filter == "team" && !is_team {
                        return false;
                    }
                    q.is_empty()
                        || p.name.to_ascii_lowercase().contains(&q)
                        || p.weapon.to_ascii_lowercase().contains(&q)
                })
                .collect();

            match self.roster_sort.as_str() {
                "health" => list.sort_by(|a, b| b.health.cmp(&a.health).then_with(|| a.name.cmp(&b.name))),
                "team" => list.sort_by(|a, b| a.team.cmp(&b.team).then_with(|| a.name.cmp(&b.name))),
                _ => list.sort_by(|a, b| a.name.cmp(&b.name)),
            }

            ScrollArea::vertical().max_height(260.0).show(ui, |ui| {
                if list.is_empty() {
                    ui.colored_label(
                        IMGUI_TEXT_DISABLED,
                        if snapshot.players.is_empty() {
                            "No player data received."
                        } else {
                            "No players match filters."
                        },
                    );
                }
                for p in list {
                    let sel = *selected_id == Some(p.id);
                    let name = if p.name.is_empty() {
                        format!("Player {}", p.id)
                    } else {
                        p.name.clone()
                    };
                    let hp = if p.alive {
                        format!("{} HP", p.health)
                    } else {
                        "DEAD".to_string()
                    };
                    let wpn = if p.weapon.is_empty() { "-" } else { p.weapon.as_str() };
                    let tag = if p.local {
                        "[YOU]"
                    } else if snapshot.is_enemy(p) {
                        "[ENEMY]"
                    } else if snapshot.is_teammate(p) {
                        "[TEAM]"
                    } else {
                        "[?]"
                    };
                    let line = format!("{tag} {name}  |  {wpn}  |  {hp}");
                    if ui.selectable_label(sel, line).clicked() {
                        *selected_id = Some(p.id);
                    }
                }
            });
        });

        if let Some(sel_id) = *selected_id {
            if let Some(p) = snapshot.players.iter().find(|e| e.id == sel_id) {
                ui.add_space(4.0);
                imgui_section(ui, "Selected Player Inspector", true, |ui| {
                    ui.horizontal(|ui| {
                        let name = if p.name.is_empty() {
                            format!("Player {}", p.id)
                        } else {
                            p.name.clone()
                        };
                        ui.strong(name);
                        if ui.button("Clear").clicked() {
                            *selected_id = None;
                        }
                    });
                    let team = match p.team {
                        2 => "T",
                        3 => "CT",
                        _ => "Unknown",
                    };
                    let spotted = match p.spotted {
                        Some(true) => "Engine reports spotted",
                        Some(false) => "Not spotted",
                        None => "Spotted unavailable",
                    };
                    ui.label(format!(
                        "{} · {} · Team {}",
                        if p.alive { "Alive" } else { "Dead" },
                        spotted,
                        team
                    ));
                    ui.label(format!(
                        "HP: {}   Armor: {}   Weapon: {}",
                        p.health,
                        p.armor.map_or("-".to_string(), |a| a.to_string()),
                        if p.weapon.is_empty() { "-" } else { p.weapon.as_str() }
                    ));
                    ui.label(format!(
                        "Pos: X {:.1} · Y {:.1} · Z {:.1}",
                        p.position.x, p.position.y, p.position.z
                    ));
                });
            }
        }
    }

    fn ui_hosting_tab(&mut self, ui: &mut Ui, target_url: &str) {
        let (lan, funnel, lan_msg, funnel_msg, busy_lan, busy_funnel) = {
            let st = self.hosting.lock().unwrap();
            (
                st.lan.clone(),
                st.funnel.clone(),
                st.lan_msg.clone(),
                st.funnel_msg.clone(),
                st.busy_lan,
                st.busy_funnel,
            )
        };

        // Auto-poll Tailscale Funnel status every 500 ms while starting
        if !busy_funnel
            && funnel.as_ref().map_or(false, |f| f.starting)
            && self.last_funnel_poll.elapsed() >= Duration::from_millis(500)
        {
            self.last_funnel_poll = Instant::now();
            self.trigger_hosting_request(target_url, "funnel", None);
        }

        imgui_section(ui, "Local Network Sharing", true, |ui| {
            let mut active = lan.as_ref().map_or(false, |s| s.enabled);
            ui.add_enabled_ui(!busy_lan, |ui| {
                if ui.checkbox(&mut active, "Share on the local network").changed() {
                    let body = serde_json::json!({
                        "action": if active { "enable" } else { "disable" },
                        "password": if active { self.lan_password.as_str() } else { "" }
                    })
                    .to_string();
                    self.lan_password.clear();
                    self.trigger_hosting_request(target_url, "lan", Some(body));
                }
            });
            if !active {
                ui.add(
                    egui::TextEdit::singleline(&mut self.lan_password)
                        .password(true)
                        .hint_text("Optional password (16-128 chars, blank generates)"),
                );
            } else if let Some(st) = &lan {
                for u in &st.urls {
                    ui.monospace(u);
                }
                if !st.generated_password.is_empty() {
                    ui.label(format!("Generated password (user sladar): {}", st.generated_password));
                }
            }
            if !lan_msg.is_empty() {
                ui.colored_label(IMGUI_TEXT_DISABLED, lan_msg);
            }
        });

        ui.add_space(4.0);
        imgui_section(ui, "Tailscale Funnel", true, |ui| {
            let avail = funnel.as_ref().and_then(|s| s.available).unwrap_or(true);
            let active = funnel.as_ref().map_or(false, |s| s.enabled || s.starting);
            if avail && !active {
                ui.add(
                    egui::TextEdit::singleline(&mut self.funnel_password)
                        .password(true)
                        .hint_text("Optional viewer password (blank generates)"),
                );
            }
            ui.horizontal(|ui| {
                ui.add_enabled_ui(avail && !busy_funnel, |ui| {
                    let btn_lbl = if active { "Stop Funnel" } else { "Start Funnel" };
                    if ui.button(btn_lbl).clicked() {
                        let body = serde_json::json!({
                            "action": if active { "disable" } else { "enable" },
                            "password": if active { "" } else { self.funnel_password.as_str() }
                        })
                        .to_string();
                        self.funnel_password.clear();
                        self.trigger_hosting_request(target_url, "funnel", Some(body));
                    }
                });
                if ui.button("Refresh").clicked() {
                    self.trigger_hosting_request(target_url, "lan", None);
                    self.trigger_hosting_request(target_url, "funnel", None);
                }
            });
            if let Some(st) = &funnel {
                if st.enabled {
                    for u in &st.urls {
                        ui.monospace(u);
                    }
                    if !st.generated_password.is_empty() {
                        ui.label(format!("Generated password (user sladar): {}", st.generated_password));
                    }
                }
            }
            if !funnel_msg.is_empty() {
                ui.colored_label(IMGUI_TEXT_DISABLED, funnel_msg);
            }
        });
    }
}

fn tab_button(ui: &mut Ui, label: &str, active: bool) -> egui::Response {
    let fill = if active { IMGUI_TAB_ACTIVE } else { IMGUI_TAB };
    ui.add(
        egui::Button::new(RichText::new(label).color(IMGUI_TEXT))
            .fill(fill)
            .corner_radius(CornerRadius::ZERO),
    )
}

fn imgui_section(ui: &mut Ui, title: &str, default_open: bool, body: impl FnOnce(&mut Ui)) {
    Frame::new()
        .fill(IMGUI_CHILD_BG)
        .stroke(Stroke::new(1.0_f32, IMGUI_BORDER))
        .inner_margin(Margin::same(6))
        .show(ui, |ui| {
            ui.set_min_width(ui.available_width());
            egui::CollapsingHeader::new(RichText::new(title).color(IMGUI_TEXT))
                .default_open(default_open)
                .show(ui, body);
        });
}

fn rgba_color_widget(ui: &mut Ui, id_salt: &str, color: &mut RgbaColor, hex_buf: &mut String) -> bool {
    let mut changed = false;
    ui.push_id(id_salt, |ui| {
        let mut c32 = color.to_egui();
        if egui::color_picker::color_picker_color32(ui, &mut c32, egui::color_picker::Alpha::OnlyBlend) {
            *color = RgbaColor::from_egui(c32);
            *hex_buf = color.to_hex_rgba();
            changed = true;
        }
        ui.add_space(4.0);
        ui.horizontal(|ui| {
            ui.label("R");
            if ui.add(DragValue::new(&mut color.r).range(0..=255)).changed() {
                *hex_buf = color.to_hex_rgba();
                changed = true;
            }
            ui.label("G");
            if ui.add(DragValue::new(&mut color.g).range(0..=255)).changed() {
                *hex_buf = color.to_hex_rgba();
                changed = true;
            }
            ui.label("B");
            if ui.add(DragValue::new(&mut color.b).range(0..=255)).changed() {
                *hex_buf = color.to_hex_rgba();
                changed = true;
            }
            ui.label("A");
            if ui.add(DragValue::new(&mut color.a).range(0..=255)).changed() {
                *hex_buf = color.to_hex_rgba();
                changed = true;
            }
        });
        ui.horizontal(|ui| {
            ui.label("Hex/RGB");
            let resp = ui.add(egui::TextEdit::singleline(hex_buf).desired_width(180.0));
            if resp.lost_focus() {
                if let Some(parsed) = parse_color_text(hex_buf, color.a) {
                    *color = parsed;
                    *hex_buf = color.to_hex_rgba();
                    changed = true;
                } else {
                    *hex_buf = color.to_hex_rgba();
                }
            }
        });
        ui.horizontal_wrapped(|ui| {
            for preset in COLOR_PRESETS {
                let (rect, resp) = ui.allocate_exact_size(Vec2::new(16.0, 16.0), Sense::click());
                ui.painter().rect_filled(
                    rect,
                    CornerRadius::ZERO,
                    Color32::from_rgb(preset.r, preset.g, preset.b),
                );
                ui.painter().rect_stroke(
                    rect,
                    CornerRadius::ZERO,
                    Stroke::new(1.0_f32, if resp.hovered() { Color32::WHITE } else { IMGUI_BORDER }),
                    egui::StrokeKind::Inside,
                );
                if resp.clicked() {
                    *color = RgbaColor::new(preset.r, preset.g, preset.b, color.a);
                    *hex_buf = color.to_hex_rgba();
                    changed = true;
                }
            }
        });
    });
    changed
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::model::Vec3;
    use crate::rasterizer::EguiSoftwareRasterizer;

    #[test]
    fn all_imgui_tabs_render_and_rasterize() {
        let ctx = Context::default();
        let mut cfg = OverlayConfig::default();
        let mut ui_state = MenuUiState::new(&cfg);
        let mut rast = EguiSoftwareRasterizer::new();
        let mut snap = RadarSnapshot {
            sequence: 1,
            source: SourceMode::Demo,
            local_team: 3,
            map: "de_mirage".to_string(),
            ..Default::default()
        };
        snap.players.push(PlayerSnapshot {
            id: 1,
            name: "Local".to_string(),
            team: 3,
            alive: true,
            local: true,
            health: 100,
            yaw: Some(0.0),
            pitch: Some(0.0),
            position: Vec3 { x: 0.0, y: 0.0, z: 0.0 },
            ..Default::default()
        });
        snap.players.push(PlayerSnapshot {
            id: 2,
            name: "EnemyOne".to_string(),
            team: 2,
            alive: true,
            health: 75,
            weapon: "AK-47".to_string(),
            position: Vec3 { x: 250.0, y: 10.0, z: 0.0 },
            ..Default::default()
        });

        let mut selected = Some(2);
        for tab in [
            MenuTab::Boxes,
            MenuTab::Layers,
            MenuTab::Camera,
            MenuTab::Colors,
            MenuTab::Players,
            MenuTab::Hosting,
        ] {
            ui_state.active_tab = tab;
            let input = egui::RawInput {
                screen_rect: Some(egui::Rect::from_min_size(
                    egui::Pos2::ZERO,
                    egui::Vec2::new(560.0, 760.0),
                )),
                ..Default::default()
            };
            let output = ctx.run(input, |c| {
                let _ = ui_state.build(
                    c,
                    &mut cfg,
                    &snap,
                    "",
                    120,
                    true,
                    true,
                    "map de_mirage",
                    &["de_mirage".to_string()],
                    &mut selected,
                    "http://127.0.0.1:8380/",
                    "Insert",
                    1920.0,
                );
            });
            rast.apply_textures(&output.textures_delta);
            let prims = ctx.tessellate(output.shapes, 1.0);
            rast.render(560, 760, 1.0, IMGUI_WINDOW_BG, &prims);
            assert_eq!(rast.buffer.len(), 560 * 760);
            // Verify non-background pixels were drawn (titlebar, widgets, text).
            let bg = crate::rasterizer::pack_argb32(
                IMGUI_WINDOW_BG.r(),
                IMGUI_WINDOW_BG.g(),
                IMGUI_WINDOW_BG.b(),
                255,
            );
            assert!(rast.buffer.iter().any(|&px| px != bg));
        }
    }
}
