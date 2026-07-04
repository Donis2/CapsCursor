use serde::{Deserialize, Serialize};
use std::collections::HashMap;
use std::fs;
use std::path::PathBuf;
use std::sync::Mutex;
use tauri::State;

// ---------------------------------------------------------------------------
// Settings data model
// ---------------------------------------------------------------------------

#[derive(Debug, Serialize, Deserialize, Clone)]
pub struct Settings {
    pub basic: HashMap<String, String>,
    pub lalt: HashMap<String, String>,
}

impl Default for Settings {
    fn default() -> Self {
        let mut basic = HashMap::new();
        basic.insert("E".into(), "move_up_1".into());
        basic.insert("D".into(), "move_down_1".into());
        basic.insert("S".into(), "move_left_1".into());
        basic.insert("F".into(), "move_right_1".into());
        basic.insert("A".into(), "move_word_left_1".into());
        basic.insert("G".into(), "move_word_right_1".into());
        basic.insert("P".into(), "home".into());
        basic.insert("OEM_1".into(), "end".into());
        basic.insert("W".into(), "backspace".into());
        basic.insert("R".into(), "delete".into());
        basic.insert("BACK".into(), "delete_line".into());
        basic.insert("Y".into(), "move_up_5".into());
        basic.insert("B".into(), "move_down_5".into());
        basic.insert("N".into(), "select_word_right".into());
        basic.insert("M".into(), "select_down_5".into());
        basic.insert("I".into(), "select_up".into());
        basic.insert("K".into(), "select_down".into());
        basic.insert("J".into(), "select_left".into());
        basic.insert("L".into(), "select_right".into());
        basic.insert("U".into(), "select_home".into());
        basic.insert("O".into(), "select_end".into());
        basic.insert("H".into(), "select_word_left".into());
        basic.insert("OEM_PERIOD".into(), "select_word_right".into());
        basic.insert("OEM_4".into(), "delete_to_line_start".into());
        basic.insert("OEM_2".into(), "delete_to_line_end".into());
        basic.insert("F4".into(), "toggle_transparency".into());
        basic.insert("F6".into(), "toggle_always_on_top".into());
        basic.insert("TAB".into(), "do_nothing".into());

        let mut lalt = HashMap::new();
        lalt.insert("E".into(), "move_up_3".into());
        lalt.insert("D".into(), "move_down_3".into());
        lalt.insert("S".into(), "move_left_5".into());
        lalt.insert("F".into(), "move_right_5".into());
        lalt.insert("A".into(), "move_word_left_3".into());
        lalt.insert("G".into(), "move_word_right_3".into());
        lalt.insert("P".into(), "page_begin".into());
        lalt.insert("OEM_1".into(), "page_end".into());
        lalt.insert("I".into(), "select_up_3".into());
        lalt.insert("K".into(), "select_down_3".into());
        lalt.insert("J".into(), "select_left_5".into());
        lalt.insert("L".into(), "select_right_5".into());
        lalt.insert("Y".into(), "select_up_30".into());
        lalt.insert("N".into(), "select_down_30".into());
        lalt.insert("H".into(), "select_word_left_3".into());
        lalt.insert("OEM_PERIOD".into(), "select_word_right_3".into());
        lalt.insert("OEM_COMMA".into(), "select_current_line".into());
        lalt.insert("U".into(), "select_to_page_top".into());
        lalt.insert("O".into(), "select_to_page_bottom".into());
        lalt.insert("W".into(), "delete_word_back".into());
        lalt.insert("R".into(), "delete_word_forward".into());
        lalt.insert("OEM_4".into(), "delete_to_page_start".into());
        lalt.insert("OEM_2".into(), "delete_to_page_end".into());
        lalt.insert("BACK".into(), "delete_all".into());
        lalt.insert("Q".into(), "activate_center_window".into());
        lalt.insert("Z".into(), "send_to_bottom".into());
        lalt.insert("B".into(), "scroll_down_line".into());
        lalt.insert("OEM_MINUS".into(), "jump_page_top".into());
        lalt.insert("OEM_PLUS".into(), "jump_page_bottom".into());

        Settings { basic, lalt }
    }
}

pub struct AppState {
    pub settings_path: PathBuf,
    pub settings: Mutex<Settings>,
}

// ---------------------------------------------------------------------------
// Config file helpers
// ---------------------------------------------------------------------------

fn get_settings_path(_app_handle: &tauri::AppHandle) -> PathBuf {
    // The settings.json lives next to the C++ executable (capslock-plus-cpp.exe).
    // The setting.exe is also in the same directory.
    let exe_dir = std::env::current_exe()
        .ok()
        .and_then(|p| p.parent().map(|p| p.to_path_buf()))
        .unwrap_or_else(|| PathBuf::from("."));
    exe_dir.join("settings.json")
}

fn load_settings(path: &PathBuf) -> Settings {
    match fs::read_to_string(path) {
        Ok(content) => serde_json::from_str(&content).unwrap_or_default(),
        Err(_) => Settings::default(),
    }
}

fn save_settings(path: &PathBuf, settings: &Settings) -> Result<(), String> {
    let content = serde_json::to_string_pretty(settings).map_err(|e| e.to_string())?;
    fs::write(path, content).map_err(|e| e.to_string())?;
    Ok(())
}

// ---------------------------------------------------------------------------
// Tauri commands
// ---------------------------------------------------------------------------

#[tauri::command]
fn get_settings(state: State<AppState>) -> Result<Settings, String> {
    let s = state.settings.lock().map_err(|e| e.to_string())?;
    Ok(s.clone())
}

#[tauri::command]
fn update_binding(
    state: State<AppState>,
    group: String,
    key: String,
    action: String,
) -> Result<(), String> {
    let mut s = state.settings.lock().map_err(|e| e.to_string())?;
    let map = if group == "basic" {
        &mut s.basic
    } else {
        &mut s.lalt
    };
    if action.is_empty() {
        map.remove(&key);
    } else {
        map.insert(key, action);
    }
    save_settings(&state.settings_path, &s)?;
    Ok(())
}

#[tauri::command]
fn reset_settings(state: State<AppState>) -> Result<Settings, String> {
    let defaults = Settings::default();
    save_settings(&state.settings_path, &defaults)?;
    let mut s = state.settings.lock().map_err(|e| e.to_string())?;
    *s = defaults.clone();
    Ok(defaults)
}

#[tauri::command]
fn get_available_actions() -> Vec<ActionInfo> {
    vec![
        ActionInfo { id: "move_up_1".into(), name: "↑ 上移 1".into(), group: "basic".into() },
        ActionInfo { id: "move_down_1".into(), name: "↓ 下移 1".into(), group: "basic".into() },
        ActionInfo { id: "move_left_1".into(), name: "← 左移 1".into(), group: "basic".into() },
        ActionInfo { id: "move_right_1".into(), name: "→ 右移 1".into(), group: "basic".into() },
        ActionInfo { id: "move_word_left_1".into(), name: "← 左移单词".into(), group: "basic".into() },
        ActionInfo { id: "move_word_right_1".into(), name: "→ 右移单词".into(), group: "basic".into() },
        ActionInfo { id: "home".into(), name: "行首".into(), group: "basic".into() },
        ActionInfo { id: "end".into(), name: "行尾".into(), group: "basic".into() },
        ActionInfo { id: "backspace".into(), name: "← 退格删除".into(), group: "basic".into() },
        ActionInfo { id: "delete".into(), name: "→ Delete 删除".into(), group: "basic".into() },
        ActionInfo { id: "delete_line".into(), name: "删除整行".into(), group: "basic".into() },
        ActionInfo { id: "move_up_5".into(), name: "↑ 上移 5".into(), group: "basic".into() },
        ActionInfo { id: "move_down_5".into(), name: "↓ 下移 5".into(), group: "basic".into() },
        ActionInfo { id: "select_word_right".into(), name: "→ 选单词".into(), group: "basic".into() },
        ActionInfo { id: "select_down_5".into(), name: "↓ 选 5 行".into(), group: "basic".into() },
        ActionInfo { id: "select_up".into(), name: "↑ 向上选".into(), group: "basic".into() },
        ActionInfo { id: "select_down".into(), name: "↓ 向下选".into(), group: "basic".into() },
        ActionInfo { id: "select_left".into(), name: "← 向左选".into(), group: "basic".into() },
        ActionInfo { id: "select_right".into(), name: "→ 向右选".into(), group: "basic".into() },
        ActionInfo { id: "select_home".into(), name: "选至行首".into(), group: "basic".into() },
        ActionInfo { id: "select_end".into(), name: "选至行尾".into(), group: "basic".into() },
        ActionInfo { id: "select_word_left".into(), name: "← 选单词".into(), group: "basic".into() },
        ActionInfo { id: "delete_to_line_start".into(), name: "删至行首".into(), group: "basic".into() },
        ActionInfo { id: "delete_to_line_end".into(), name: "删至行尾".into(), group: "basic".into() },
        ActionInfo { id: "toggle_transparency".into(), name: "透明度切换".into(), group: "basic".into() },
        ActionInfo { id: "toggle_always_on_top".into(), name: "置顶切换".into(), group: "basic".into() },
        ActionInfo { id: "do_nothing".into(), name: "无操作".into(), group: "basic".into() },
        // LAlt actions
        ActionInfo { id: "move_up_3".into(), name: "↑ 上移 3".into(), group: "lalt".into() },
        ActionInfo { id: "move_down_3".into(), name: "↓ 下移 3".into(), group: "lalt".into() },
        ActionInfo { id: "move_left_5".into(), name: "← 左移 5".into(), group: "lalt".into() },
        ActionInfo { id: "move_right_5".into(), name: "→ 右移 5".into(), group: "lalt".into() },
        ActionInfo { id: "move_word_left_3".into(), name: "← 左移 3 单词".into(), group: "lalt".into() },
        ActionInfo { id: "move_word_right_3".into(), name: "→ 右移 3 单词".into(), group: "lalt".into() },
        ActionInfo { id: "page_begin".into(), name: "页首".into(), group: "lalt".into() },
        ActionInfo { id: "page_end".into(), name: "页尾".into(), group: "lalt".into() },
        ActionInfo { id: "select_up_3".into(), name: "↑ 向上选 3".into(), group: "lalt".into() },
        ActionInfo { id: "select_down_3".into(), name: "↓ 向下选 3".into(), group: "lalt".into() },
        ActionInfo { id: "select_left_5".into(), name: "← 向左选 5".into(), group: "lalt".into() },
        ActionInfo { id: "select_right_5".into(), name: "→ 向右选 5".into(), group: "lalt".into() },
        ActionInfo { id: "select_up_30".into(), name: "↑ 向上选 30".into(), group: "lalt".into() },
        ActionInfo { id: "select_down_30".into(), name: "↓ 向下选 30".into(), group: "lalt".into() },
        ActionInfo { id: "select_word_left_3".into(), name: "← 选 3 单词".into(), group: "lalt".into() },
        ActionInfo { id: "select_word_right_3".into(), name: "→ 选 3 单词".into(), group: "lalt".into() },
        ActionInfo { id: "select_current_line".into(), name: "选中当前行".into(), group: "lalt".into() },
        ActionInfo { id: "select_to_page_top".into(), name: "选至页首".into(), group: "lalt".into() },
        ActionInfo { id: "select_to_page_bottom".into(), name: "选至页尾".into(), group: "lalt".into() },
        ActionInfo { id: "delete_word_back".into(), name: "← 删单词".into(), group: "lalt".into() },
        ActionInfo { id: "delete_word_forward".into(), name: "→ 删单词".into(), group: "lalt".into() },
        ActionInfo { id: "delete_to_page_start".into(), name: "删至页首".into(), group: "lalt".into() },
        ActionInfo { id: "delete_to_page_end".into(), name: "删至页尾".into(), group: "lalt".into() },
        ActionInfo { id: "delete_all".into(), name: "全选删除".into(), group: "lalt".into() },
        ActionInfo { id: "activate_center_window".into(), name: "激活中央窗口".into(), group: "lalt".into() },
        ActionInfo { id: "send_to_bottom".into(), name: "窗口置底".into(), group: "lalt".into() },
        ActionInfo { id: "scroll_down_line".into(), name: "下滚一行".into(), group: "lalt".into() },
        ActionInfo { id: "jump_page_top".into(), name: "跳至页顶".into(), group: "lalt".into() },
        ActionInfo { id: "jump_page_bottom".into(), name: "跳至页底".into(), group: "lalt".into() },
    ]
}

#[derive(Debug, Serialize, Clone)]
pub struct ActionInfo {
    pub id: String,
    pub name: String,
    pub group: String,
}

#[cfg_attr(mobile, tauri::mobile_entry_point)]
pub fn run() {
    tauri::Builder::default()
        .setup(|app| {
            if cfg!(debug_assertions) {
                app.handle().plugin(
                    tauri_plugin_log::Builder::default()
                        .level(log::LevelFilter::Info)
                        .build(),
                )?;
            }

            let settings_path = get_settings_path(app.handle());
            let settings = load_settings(&settings_path);
            app.manage(AppState {
                settings_path,
                settings: Mutex::new(settings),
            });

            Ok(())
        })
        .invoke_handler(tauri::generate_handler![
            get_settings,
            update_binding,
            reset_settings,
            get_available_actions,
        ])
        .run(tauri::generate_context!())
        .expect("error while running tauri application");
}