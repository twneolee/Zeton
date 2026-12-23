use std::collections::HashMap;
use std::env;
use std::fs;
use std::process;

const SCBIN_MAGIC: u32 = 0x5A4E_534D; // "ZNSM" (ZeroN State Machine)
const ACTION_NONE: u16 = 0xFFFF;
const ACTION_BRK: u16 = 0xFFFE;

#[derive(Debug)]
struct TransitionDef {
    event: String,
    target: String,
    has_brk: bool,
    script: Option<String>,
}

#[derive(Debug)]
struct StateDef {
    id: String,
    onentry_brk: bool,
    onentry_script: Option<String>,
    onexit_brk: bool,
    onexit_script: Option<String>,
    transitions: Vec<TransitionDef>,
}

fn main() {
    let args: Vec<String> = env::args().collect();
    if args.len() < 2 {
        print_usage();
        process::exit(1);
    }

    match args[1].as_str() {
        "compile" => cmd_compile(&args[2..]),
        "inspect" => cmd_inspect(&args[2..]),
        _ => {
            print_usage();
            process::exit(1);
        }
    }
}

fn print_usage() {
    eprintln!("ZeroN OS SCXML Standalone Compiler (zeron-scxmlc v0.1.0)");
    eprintln!("用法:");
    eprintln!("  1. 編譯並驗證熱替換狀態機:");
    eprintln!("     zeron-scxmlc compile --input <flow.scxml> --symbols <app.actions.json> --output <override.scbin> [--release]");
    eprintln!("  2. 檢視 .scbin 二進位檔內容:");
    eprintln!("     zeron-scxmlc inspect <override.scbin>");
}

/// 子命令 1：讀取 .actions.json 符號表，驗證 .scxml 並輸出 .scbin
fn cmd_compile(args: &[String]) {
    let mut input_path = None;
    let mut symbols_path = None;
    let mut output_path = None;
    let mut strip_brk = false;

    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--input" | "-i" if i + 1 < args.len() => {
                input_path = Some(args[i + 1].clone());
                i += 2;
            }
            "--symbols" | "-s" if i + 1 < args.len() => {
                symbols_path = Some(args[i + 1].clone());
                i += 2;
            }
            "--output" | "-o" if i + 1 < args.len() => {
                output_path = Some(args[i + 1].clone());
                i += 2;
            }
            "--release" => {
                strip_brk = true;
                i += 1;
            }
            other => {
                eprintln!("[錯誤] 未知參數: {}", other);
                process::exit(1);
            }
        }
    }

    let input_path = input_path.unwrap_or_else(|| {
        eprintln!("[錯誤] 缺少 --input <flow.scxml>");
        process::exit(1);
    });
    let symbols_path = symbols_path.unwrap_or_else(|| {
        eprintln!("[錯誤] 缺少 --symbols <app.actions.json>");
        process::exit(1);
    });
    let output_path = output_path.unwrap_or_else(|| {
        eprintln!("[錯誤] 缺少 --output <override.scbin>");
        process::exit(1);
    });

    // 1. 讀取並解析執行檔的 .actions.json 符號表
    let symbols_json = fs::read_to_string(&symbols_path).unwrap_or_else(|e| {
        eprintln!("[錯誤] 無法讀取符號表 {}: {}", symbols_path, e);
        process::exit(1);
    });
    let action_symbol_map = parse_actions_json(&symbols_json);
    println!(
        "[Info] 已載入符號表 ({}): 共 {} 個已註冊 Action 函式",
        symbols_path,
        action_symbol_map.len()
    );

    // 2. 讀取並解析目標 SCXML 檔案
    let xml_content = fs::read_to_string(&input_path).unwrap_or_else(|e| {
        eprintln!("[錯誤] 無法讀取 SCXML {}: {}", input_path, e);
        process::exit(1);
    });
    let (initial_state, states) = parse_scxml(&xml_content);

    // 3. 建立 State 與 Event ID 映射
    let mut state_map: HashMap<String, u16> = HashMap::new();
    for (idx, st) in states.iter().enumerate() {
        if state_map.insert(st.id.clone(), idx as u16).is_some() {
            eprintln!("[驗證失敗] 重複的 State ID: {}", st.id);
            process::exit(1);
        }
    }

    let initial_state_id = *state_map.get(&initial_state).unwrap_or_else(|| {
        eprintln!(
            "[驗證失敗] 初始狀態 '{}' 不存在於 <state> 清單中",
            initial_state
        );
        process::exit(1);
    });

    let mut event_map: HashMap<String, u16> = HashMap::new();
    let mut next_ev_id: u16 = 0;
    for st in &states {
        for tr in &st.transitions {
            if !event_map.contains_key(&tr.event) {
                event_map.insert(tr.event.clone(), next_ev_id);
                next_ev_id += 1;
            }
        }
    }

    // 4. 嚴格比對符號表並編碼 Transition Rules
    let resolve_action = |script_opt: &Option<String>, has_brk: bool, context_desc: &str| -> u16 {
        if has_brk && !strip_brk {
            return ACTION_BRK;
        }
        match script_opt {
            Some(raw_fn) => {
                let fn_name = raw_fn.trim_end_matches("()").trim();
                *action_symbol_map.get(fn_name).unwrap_or_else(|| {
                    eprintln!(
                        "[安全驗證失敗] {} 呼叫了未註冊的動作函式 '{}()'！",
                        context_desc, fn_name
                    );
                    eprintln!(
                        "  -> 目標執行檔僅允許以下動作: {:?}",
                        action_symbol_map.keys()
                    );
                    process::exit(1);
                })
            }
            None => ACTION_NONE,
        }
    };

    let mut rules_bytes: Vec<u8> = Vec::new();
    let mut transition_count: u16 = 0;

    for st in &states {
        let from_id = state_map[&st.id];
        let exit_act = resolve_action(
            &st.onexit_script,
            st.onexit_brk,
            &format!("State '{}' <onexit>", st.id),
        );

        for tr in &st.transitions {
            let ev_id = event_map[&tr.event];
            let to_id = *state_map.get(&tr.target).unwrap_or_else(|| {
                eprintln!(
                    "[驗證失敗] State '{}' 的轉移目標 '{}' 不存在",
                    st.id, tr.target
                );
                process::exit(1);
            });
            let target_st = &states[to_id as usize];

            let trans_act = resolve_action(
                &tr.script,
                tr.has_brk,
                &format!("Transition '{} -> {}'", st.id, tr.target),
            );
            let entry_act = resolve_action(
                &target_st.onentry_script,
                target_st.onentry_brk,
                &format!("State '{}' <onentry>", target_st.id),
            );

            rules_bytes.extend_from_slice(&from_id.to_le_bytes());
            rules_bytes.extend_from_slice(&ev_id.to_le_bytes());
            rules_bytes.extend_from_slice(&to_id.to_le_bytes());
            rules_bytes.extend_from_slice(&exit_act.to_le_bytes());
            rules_bytes.extend_from_slice(&trans_act.to_le_bytes());
            rules_bytes.extend_from_slice(&entry_act.to_le_bytes());
            transition_count += 1;
        }
    }

    // 5. 組裝 .scbin 檔 (Header 16 Bytes 含 CRC32 校驗碼 + Rules)
    let mut payload: Vec<u8> = Vec::new();
    payload.extend_from_slice(&SCBIN_MAGIC.to_le_bytes());
    payload.extend_from_slice(&1u16.to_le_bytes()); // version = 1
    payload.extend_from_slice(&initial_state_id.to_le_bytes());
    payload.extend_from_slice(&(states.len() as u16).to_le_bytes());
    payload.extend_from_slice(&transition_count.to_le_bytes());
    payload.extend_from_slice(&rules_bytes);

    let checksum = crc32(&payload);
    let mut final_scbin = Vec::with_capacity(payload.len() + 4);
    final_scbin.extend_from_slice(&payload);
    final_scbin.extend_from_slice(&checksum.to_le_bytes());

    fs::write(&output_path, &final_scbin).unwrap_or_else(|e| {
        eprintln!("[錯誤] 寫入輸出檔 {} 失敗: {}", output_path, e);
        process::exit(1);
    });

    println!(
        "[成功] 已生成熱替換狀態機 {} ({} bytes, {} States, {} Transitions, CRC32={:#010x})",
        output_path,
        final_scbin.len(),
        states.len(),
        transition_count,
        checksum
    );
}

/// 子命令 2：檢視並驗證 .scbin 檔案內容
fn cmd_inspect(args: &[String]) {
    if args.is_empty() {
        eprintln!("[錯誤] 請指定 .scbin 檔案路徑");
        process::exit(1);
    }
    let data = fs::read(&args[0]).expect("無法讀取 .scbin 檔案");
    if data.len() < 16 {
        eprintln!("[錯誤] 檔案長度不足，非合法 .scbin");
        process::exit(1);
    }

    let (payload, crc_bytes) = data.split_at(data.len() - 4);
    let stored_crc = u32::from_le_bytes(crc_bytes.try_into().unwrap());
    let calc_crc = crc32(payload);

    let magic = u32::from_le_bytes(payload[0..4].try_into().unwrap());
    let version = u16::from_le_bytes(payload[4..6].try_into().unwrap());
    let init_state = u16::from_le_bytes(payload[6..8].try_into().unwrap());
    let state_cnt = u16::from_le_bytes(payload[8..10].try_into().unwrap());
    let trans_cnt = u16::from_le_bytes(payload[10..12].try_into().unwrap());

    println!("=== ZeroN SCBIN 映像檢視器 ===");
    println!(
        "Magic        : {:#010x} ({})",
        magic,
        if magic == SCBIN_MAGIC {
            "OK"
        } else {
            "INVALID"
        }
    );
    println!("Version      : {}", version);
    println!("Initial State: {}", init_state);
    println!("States / Rule: {} / {}", state_cnt, trans_cnt);
    println!(
        "CRC32 校驗   : {:#010x} ({})",
        stored_crc,
        if stored_crc == calc_crc {
            "PASS"
        } else {
            "CORRUPTED!"
        }
    );

    let rules_raw = &payload[12..];
    for idx in 0..(trans_cnt as usize) {
        let off = idx * 12;
        let from_s = u16::from_le_bytes(rules_raw[off..off + 2].try_into().unwrap());
        let ev_id = u16::from_le_bytes(rules_raw[off + 2..off + 4].try_into().unwrap());
        let to_s = u16::from_le_bytes(rules_raw[off + 4..off + 6].try_into().unwrap());
        let exit_a = u16::from_le_bytes(rules_raw[off + 6..off + 8].try_into().unwrap());
        let tran_a = u16::from_le_bytes(rules_raw[off + 8..off + 10].try_into().unwrap());
        let entr_a = u16::from_le_bytes(rules_raw[off + 10..off + 12].try_into().unwrap());
        println!(
            "  Rule #{:02}: State({}) + Event({}) -> State({}) [onExit={}, trans={}, onEntry={}]",
            idx,
            from_s,
            ev_id,
            to_s,
            fmt_act(exit_a),
            fmt_act(tran_a),
            fmt_act(entr_a)
        );
    }
}

fn fmt_act(id: u16) -> String {
    match id {
        ACTION_NONE => "None".to_string(),
        ACTION_BRK => "<z:brk!>".to_string(),
        other => format!("Act#{}", other),
    }
}

/// 零依賴解析簡易 .actions.json 格式，例如: {"actions": {"on_enter_idle": 0, "on_enter_inferencing": 1}}
fn parse_actions_json(json: &str) -> HashMap<String, u16> {
    let mut map = HashMap::new();
    let body_start = json
        .find("\"actions\"")
        .and_then(|p| json[p..].find('{').map(|b| p + b + 1));
    let body_end = body_start.and_then(|s| json[s..].find('}').map(|e| s + e));

    if let (Some(s), Some(e)) = (body_start, body_end) {
        for pair in json[s..e].split(',') {
            let parts: Vec<&str> = pair.split(':').collect();
            if parts.len() == 2 {
                let key = parts[0].trim().trim_matches('"').to_string();
                if let Ok(val) = parts[1].trim().parse::<u16>() {
                    if !key.is_empty() {
                        map.insert(key, val);
                    }
                }
            }
        }
    }
    map
}

/// 標準 IEEE 802.3 CRC32 校驗計算（確保熱替換傳入的 .scbin 在記憶體中零損毀）
fn crc32(data: &[u8]) -> u32 {
    let mut crc: u32 = 0xFFFF_FFFF;
    for &byte in data {
        crc ^= byte as u32;
        for _ in 0..8 {
            crc = if (crc & 1) != 0 {
                (crc >> 1) ^ 0xEDB8_8320
            } else {
                crc >> 1
            };
        }
    }
    !crc
}

/// SCXML 解析器（與 build.rs 保持一致語法規範）
fn parse_scxml(xml: &str) -> (String, Vec<StateDef>) {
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

        let (onentry_brk, onentry_script) = parse_lifecycle(block, "onentry");
        let (onexit_brk, onexit_script) = parse_lifecycle(block, "onexit");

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
                    .expect("<transition> 缺少結尾標籤 </transition>")
                    + tag_close;
                let inner = &block[tag_close + 1..tr_end];
                (
                    inner.contains("<z:brk"),
                    extract_tag_text(inner, "script"),
                    tr_end + 13,
                )
            };

            transitions.push(TransitionDef {
                event,
                target,
                has_brk,
                script,
            });
            t_pos = next_offset;
        }

        states.push(StateDef {
            id,
            onentry_brk,
            onentry_script,
            onexit_brk,
            onexit_script,
            transitions,
        });
        pos = st_end + 8;
    }
    (initial, states)
}

fn parse_lifecycle(block: &str, tag: &str) -> (bool, Option<String>) {
    let open = format!("<{}>", tag);
    let close = format!("</{}>", tag);
    if let (Some(s), Some(e)) = (block.find(&open), block.find(&close)) {
        let inner = &block[s + open.len()..e];
        (inner.contains("<z:brk"), extract_tag_text(inner, "script"))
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
