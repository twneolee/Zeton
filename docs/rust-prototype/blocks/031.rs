use std::collections::HashMap;
use std::env;
use std::fs;
use std::path::Path;

const SCBIN_MAGIC: u32 = 0x5A4E_534D; // "ZNSM"
const ACTION_NONE: u16 = 0xFFFF;
const ACTION_BRK: u16 = 0xFFFE; // 特殊內建動作：觸發硬體除錯陷阱 (ebreak / brk #0)

#[derive(Debug, Clone)]
struct RawTransition {
    event: String,
    target: String,
    has_brk: bool,
    script: Option<String>,
}

#[derive(Debug, Clone)]
struct RawState {
    id: String,
    onentry_brk: bool,
    onentry_script: Option<String>,
    onexit_brk: bool,
    onexit_script: Option<String>,
    transitions: Vec<RawTransition>,
}

fn main() {
    let scxml_path = "npud.scxml";
    println!("cargo:rerun-if-changed={}", scxml_path);

    let xml_content = fs::read_to_string(scxml_path)
        .expect("找不到 npud.scxml 檔案，請確認檔案位於專案根目錄");

    // 判斷是否為 Release 量產建置（Release 模式會自動剔除所有 <z:brk/> 標籤）
    let is_release = env::var("PROFILE").unwrap_or_default() == "release";

    // 1. 解析 SCXML 結構
    let (initial_state_name, states) = parse_scxml(&xml_content);

    // 2. 建立 State / Event / Action 的數字 ID 映射表
    let mut state_map: HashMap<String, u16> = HashMap::new();
    for (idx, st) in states.iter().enumerate() {
        state_map.insert(st.id.clone(), idx as u16);
    }

    let initial_state_id = *state_map
        .get(&initial_state_name)
        .expect("initial 指定的狀態不存在於 <state> 清單中");

    let mut event_names: Vec<String> = Vec::new();
    let mut event_map: HashMap<String, u16> = HashMap::new();
    for st in &states {
        for tr in &st.transitions {
            if !event_map.contains_key(&tr.event) {
                let id = event_names.len() as u16;
                event_names.push(tr.event.clone());
                event_map.insert(tr.event.clone(), id);
            }
        }
    }

    // 收集所有業務動作函式名稱並指派 Action ID
    let mut action_names: Vec<String> = Vec::new();
    let mut action_map: HashMap<String, u16> = HashMap::new();
    let mut register_action = |fn_name: &str| -> u16 {
        let clean_name = fn_name.trim_end_matches("()").trim().to_string();
        if let Some(&id) = action_map.get(&clean_name) {
            id
        } else {
            let id = action_names.len() as u16;
            action_names.push(clean_name.clone());
            action_map.insert(clean_name, id);
            id
        }
    };

    // 編碼每條 Transition Rule (固定 12 Bytes 緊湊二進位格式)
    // 格式: [from_state: u16, event_id: u16, to_state: u16, on_exit: u16, trans_act: u16, on_entry: u16]
    let mut rules_bytes: Vec<u8> = Vec::new();
    let mut transition_count: u16 = 0;

    for st in &states {
        let from_id = state_map[&st.id];
        let exit_act = if st.onexit_brk && !is_release {
            ACTION_BRK
        } else if let Some(ref s) = st.onexit_script {
            register_action(s)
        } else {
            ACTION_NONE
        };

        for tr in &st.transitions {
            let ev_id = event_map[&tr.event];
            let to_id = *state_map
                .get(&tr.target)
                .unwrap_or_else(|| panic!("找不到目標狀態: {}", tr.target));
            let target_st = &states[to_id as usize];

            let trans_act = if tr.has_brk && !is_release {
                ACTION_BRK
            } else if let Some(ref s) = tr.script {
                register_action(s)
            } else {
                ACTION_NONE
            };

            let entry_act = if target_st.onentry_brk && !is_release {
                ACTION_BRK
            } else if let Some(ref s) = target_st.onentry_script {
                register_action(s)
            } else {
                ACTION_NONE
            };

            rules_bytes.extend_from_slice(&from_id.to_le_bytes());
            rules_bytes.extend_from_slice(&ev_id.to_le_bytes());
            rules_bytes.extend_from_slice(&to_id.to_le_bytes());
            rules_bytes.extend_from_slice(&exit_act.to_le_bytes());
            rules_bytes.extend_from_slice(&trans_act.to_le_bytes());
            rules_bytes.extend_from_slice(&entry_act.to_le_bytes());
            transition_count += 1;
        }
    }

    // 3. 組合 .scbin 完整二進位檔 (Header 12 Bytes + Rules)
    let mut scbin: Vec<u8> = Vec::new();
    scbin.extend_from_slice(&SCBIN_MAGIC.to_le_bytes());
    scbin.extend_from_slice(&1u16.to_le_bytes()); // version = 1
    scbin.extend_from_slice(&initial_state_id.to_le_bytes());
    scbin.extend_from_slice(&(states.len() as u16).to_le_bytes());
    scbin.extend_from_slice(&transition_count.to_le_bytes());
    scbin.extend_from_slice(&rules_bytes);

    let out_dir = env::var("OUT_DIR").unwrap();
    let scbin_out_path = Path::new(&out_dir).join("npud.scbin");
    fs::write(&scbin_out_path, &scbin).expect("寫入 npud.scbin 失敗");

    // 4. 生成 Rust 骨架程式碼 scxml_gen.rs (含 Actions Trait 與 Debug 名稱對照表)
    let gen_rs = generate_rust_skeleton(&states, &event_names, &action_names, initial_state_id);
    let rs_out_path = Path::new(&out_dir).join("scxml_gen.rs");
    fs::write(&rs_out_path, gen_rs).expect("寫入 scxml_gen.rs 失敗");
}

/// 極簡零依賴 SCXML 標籤解析器（支援 <scxml>, <state>, <onentry>, <onexit>, <transition>, <script>, <z:brk/>）
fn parse_scxml(xml: &str) -> (String, Vec<RawState>) {
    let initial = extract_attr(xml, "initial").unwrap_or_else(|| "Idle".to_string());
    let mut states = Vec::new();

    let mut pos = 0;
    while let Some(st_start) = xml[pos..].find("<state ") {
        let abs_start = pos + st_start;
        let st_end = xml[abs_start..]
            .find("</state>")
            .expect("<state> 缺少結尾標籤 </state>")
            + abs_start;
        let block = &xml[abs_start..st_end];

        let id = extract_attr(block, "id").expect("<state> 缺少 id 屬性");

        let (onentry_brk, onentry_script) = parse_lifecycle_block(block, "onentry");
        let (onexit_brk, onexit_script) = parse_lifecycle_block(block, "onexit");

        let mut transitions = Vec::new();
        let mut t_pos = 0;
        while let Some(tr_start) = block[t_pos..].find("<transition ") {
            let t_abs = t_pos + tr_start;
            let tag_close = block[t_abs..].find('>').unwrap() + t_abs;
            let tag_header = &block[t_abs..=tag_close];

            let event = extract_attr(tag_header, "event").unwrap_or_default();
            let target = extract_attr(tag_header, "target").unwrap_or_else(|| id.clone());

            let (has_brk, script, next_offset) = if tag_header.ends_with("/>") {
                (false, None, tag_close + 1)
            } else {
                let tr_end = block[tag_close..]
                    .find("</transition>")
                    .expect("<transition> 缺少結尾標籤")
                    + tag_close;
                let inner = &block[tag_close + 1..tr_end];
                let has_brk = inner.contains("<z:brk");
                let script = extract_tag_text(inner, "script");
                (has_brk, script, tr_end + "</transition>".len())
            };

            transitions.push(RawTransition {
                event,
                target,
                has_brk,
                script,
            });
            t_pos = next_offset;
        }

        states.push(RawState {
            id,
            onentry_brk,
            onentry_script,
            onexit_brk,
            onexit_script,
            transitions,
        });

        pos = st_end + "</state>".len();
    }

    (initial, states)
}

fn parse_lifecycle_block(block: &str, tag: &str) -> (bool, Option<String>) {
    let open = format!("<{}>", tag);
    let close = format!("</{}>", tag);
    if let (Some(s), Some(e)) = (block.find(&open), block.find(&close)) {
        let inner = &block[s + open.len()..e];
        let has_brk = inner.contains("<z:brk");
        let script = extract_tag_text(inner, "script");
        (has_brk, script)
    } else {
        (false, None)
    }
}

fn extract_attr(tag: &str, attr_name: &str) -> Option<String> {
    let pattern = format!("{}=\"", attr_name);
    let start = tag.find(&pattern)? + pattern.len();
    let end = tag[start..].find('"')? + start;
    Some(tag[start..end].to_string())
}

fn extract_tag_text(xml: &str, tag: &str) -> Option<String> {
    let open = format!("<{}>", tag);
    let close = format!("</{}>", tag);
    let s = xml.find(&open)? + open.len();
    let e = xml[s..].find(&close)? + s;
    Some(xml[s..e].trim().to_string())
}

fn generate_rust_skeleton(
    states: &[RawState],
    events: &[String],
    actions: &[String],
    initial_state_id: u16,
) -> String {
    let mut out = String::new();
    out.push_str("// @generated by ZeroN SCXML AOT Compiler (build.rs) - DO NOT EDIT MANUALLY\n\n");
    out.push_str(&format!("pub const INITIAL_STATE_ID: u16 = {};\n", initial_state_id));
    out.push_str("pub const ACTION_NONE: u16 = 0xFFFF;\n");
    out.push_str("pub const ACTION_BRK: u16 = 0xFFFE;\n\n");

    // 1. State ID 常數與名稱表 (供 z-debugd 視覺化追蹤顯示)
    out.push_str("pub mod state_id {\n");
    for (i, st) in states.iter().enumerate() {
        out.push_str(&format!("    pub const {}: u16 = {};\n", st.id.to_uppercase(), i));
    }
    out.push_str("}\n\n");

    out.push_str("pub static STATE_NAMES: &[&str] = &[\n");
    for st in states {
        out.push_str(&format!("    \"{}\",\n", st.id));
    }
    out.push_str("];\n\n");

    // 2. Event ID 常數與名稱表
    out.push_str("pub mod event_id {\n");
    for (i, ev) in events.iter().enumerate() {
        out.push_str(&format!("    pub const {}: u16 = {};\n", ev.to_uppercase(), i));
    }
    out.push_str("}\n\n");

    out.push_str("pub static EVENT_NAMES: &[&str] = &[\n");
    for ev in events {
        out.push_str(&format!("    \"{}\",\n", ev));
    }
    out.push_str("];\n\n");

    // 3. 開發者只需實作的 Actions Trait 填碼骨架
    out.push_str("pub trait ScxmlActions {\n");
    for act in actions {
        out.push_str(&format!("    fn {}(&mut self);\n", act));
    }
    out.push_str("}\n\n");

    // 4. 自動生成的 Action 分派器 (包含硬體斷點處理)
