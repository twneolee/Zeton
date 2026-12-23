from pathlib import Path
import zipfile

ROOT = Path("jarvis")
ZIP_NAME = Path("zeron-os-jarvis-final.zip")
EXCLUDE_DIRS = {"target", ".git"}

FILES_PART15 = {
    # 1. 更新 libs/zeron-scxml/src/lib.rs：支援每次狀態跳轉自動寫入原子遙測槽位 (AtomicU16)
    "libs/zeron-scxml/src/lib.rs": r'''#![no_std]

use core::sync::atomic::{AtomicU16, Ordering};

pub const SCBIN_MAGIC: u32 = 0x5A4E_534D; // "ZNSM"
pub const ACTION_NONE: u16 = 0xFFFF;
pub const ACTION_BRK: u16  = 0xFFFE;

#[repr(C, packed)]
#[derive(Clone, Copy)]
pub struct TransitionRule {
    pub from_state: u16,
    pub event_id: u16,
    pub to_state: u16,
    pub on_exit_action: u16,
    pub on_trans_action: u16,
    pub on_entry_action: u16,
}

pub struct ScxmlRunner<'a> {
    pub current_state: u16,
    pub state_count: u16,
    rules: &'a [TransitionRule],
    telemetry_slot: Option<&'a AtomicU16>,
}

impl<'a> ScxmlRunner<'a> {
    pub fn from_scbin(scbin: &'a [u8], telemetry_slot: Option<&'a AtomicU16>) -> Result<Self, &'static str> {
        if scbin.len() < 12 {
            return Err("SCBIN 標頭過短");
        }
        let magic = u32::from_le_bytes([scbin[0], scbin[1], scbin[2], scbin[3]]);
        if magic != SCBIN_MAGIC {
            return Err("無效的 SCBIN Magic Number");
        }
        let initial_state = u16::from_le_bytes([scbin[6], scbin[7]]);
        let state_count   = u16::from_le_bytes([scbin[8], scbin[9]]);
        let rule_count    = u16::from_le_bytes([scbin[10], scbin[11]]) as usize;

        let rules_bytes = &scbin[12..];
        if rules_bytes.len() < rule_count * core::mem::size_of::<TransitionRule>() {
            return Err("SCBIN 規則表截斷");
        }
        let rules = unsafe {
            core::slice::from_raw_parts(rules_bytes.as_ptr() as *const TransitionRule, rule_count)
        };

        if let Some(slot) = telemetry_slot {
            slot.store(initial_state, Ordering::Release);
        }

        Ok(Self {
            current_state: initial_state,
            state_count,
            rules,
            telemetry_slot,
        })
    }

    pub fn dispatch<F>(&mut self, event: u16, mut exec_action: F) -> bool
    where
        F: FnMut(u16, u16),
    {
        for rule in self.rules {
            let from = unsafe { core::ptr::read_unaligned(&raw const rule.from_state) };
            let ev   = unsafe { core::ptr::read_unaligned(&raw const rule.event_id) };
            if from == self.current_state && ev == event {
                let to     = unsafe { core::ptr::read_unaligned(&raw const rule.to_state) };
                let exit_a = unsafe { core::ptr::read_unaligned(&raw const rule.on_exit_action) };
                let tran_a = unsafe { core::ptr::read_unaligned(&raw const rule.on_trans_action) };
                let entr_a = unsafe { core::ptr::read_unaligned(&raw const rule.on_entry_action) };

                if exit_a < ACTION_BRK { exec_action(exit_a, self.current_state); }
                if tran_a < ACTION_BRK { exec_action(tran_a, to); }

                // 更新狀態並立即寫入黑盒子遙測槽位，確保任何時刻當機都能精準回溯！
                self.current_state = to;
                if let Some(slot) = self.telemetry_slot {
                    slot.store(to, Ordering::Release);
                }

                if entr_a < ACTION_BRK { exec_action(entr_a, to); }
                return true;
            }
        }
        false
    }
}
''',

    # 2. 更新 kernel/build.rs：編譯 .scbin 時同步生成各服務的 State Name 字串對照表！
    "kernel/build.rs": r'''use std::collections::HashMap;
use std::env;
use std::fs;
use std::path::Path;

const SCBIN_MAGIC: u32 = 0x5A4E_534D;
const ACTION_NONE: u16 = 0xFFFF;
const ACTION_BRK: u16  = 0xFFFE;

struct RawTransition { event: String, target: String, script: Option<String> }
struct RawState { id: String, onentry_script: Option<String>, onexit_script: Option<String>, transitions: Vec<RawTransition> }

fn compile_scxml_to_scbin(xml_path: &str, out_scbin_path: &Path) -> Vec<String> {
    println!("cargo:rerun-if-changed={}", xml_path);
    let xml = fs::read_to_string(xml_path).unwrap_or_else(|_| panic!("找不到 SCXML 檔案: {}", xml_path));
    let (initial_name, states) = parse_scxml(&xml);

    let mut state_map = HashMap::new();
    let mut state_names = Vec::new();
    for (i, st) in states.iter().enumerate() {
        state_map.insert(st.id.clone(), i as u16);
        state_names.push(st.id.clone());
    }
    let initial_id = *state_map.get(&initial_name).unwrap_or(&0);

    let mut event_map = HashMap::new();
    let mut next_ev = 0u16;
    for st in &states {
        for tr in &st.transitions {
            if !event_map.contains_key(&tr.event) {
                event_map.insert(tr.event.clone(), next_ev);
                next_ev += 1;
            }
        }
    }

    let mut action_map = HashMap::new();
    let mut next_act = 0u16;
    let mut reg_act = |s: &str| -> u16 {
        let name = s.trim_end_matches("()").trim().to_string();
        if let Some(&id) = action_map.get(&name) { id } else {
            let id = next_act;
            next_act += 1;
            action_map.insert(name, id);
            id
        }
    };

    let mut rules_bytes = Vec::new();
    let mut tr_count: u16 = 0;
    for st in &states {
        let from_id = state_map[&st.id];
        let exit_a = st.onexit_script.as_ref().map(|s| reg_act(s)).unwrap_or(ACTION_NONE);
        for tr in &st.transitions {
            let ev_id = event_map[&tr.event];
            let to_id = *state_map.get(&tr.target).unwrap_or(&from_id);
            let target_st = &states[to_id as usize];
            let tr_a = tr.script.as_ref().map(|s| reg_act(s)).unwrap_or(ACTION_NONE);
            let en_a = target_st.onentry_script.as_ref().map(|s| reg_act(s)).unwrap_or(ACTION_NONE);
            for val in [from_id, ev_id, to_id, exit_a, tr_a, en_a] {
                rules_bytes.extend_from_slice(&val.to_le_bytes());
            }
            tr_count += 1;
        }
    }

    let mut scbin = Vec::new();
    scbin.extend_from_slice(&SCBIN_MAGIC.to_le_bytes());
    scbin.extend_from_slice(&1u16.to_le_bytes());
    scbin.extend_from_slice(&initial_id.to_le_bytes());
    scbin.extend_from_slice(&(states.len() as u16).to_le_bytes());
    scbin.extend_from_slice(&tr_count.to_le_bytes());
    scbin.extend_from_slice(&rules_bytes);

    fs::write(out_scbin_path, &scbin).unwrap();
    state_names
}

fn format_array(const_name: &str, items: &[String]) -> String {
    let inner: Vec<String> = items.iter().map(|s| format!("\"{}\"", s)).collect();
    format!("pub const {}: &[&str] = &[{}];\n", const_name, inner.join(", "))
}

fn main() {
    let out_dir = env::var("OUT_DIR").unwrap();
    let out = Path::new(&out_dir);
    let s_init  = compile_scxml_to_scbin("../servers/z-init/z_init.scxml", &out.join("z_init.scbin"));
    let s_npud  = compile_scxml_to_scbin("../servers/z-npud/z_npud.scxml", &out.join("z_npud.scbin"));
    let s_agent = compile_scxml_to_scbin("../servers/z-agentd/z_agentd.scxml", &out.join("z_agentd.scbin"));

    let mut names_rs = String::from("// Auto-generated SCXML State Name Tables\n");
    names_rs.push_str(&format_array("ZINIT_STATE_NAMES", &s_init));
    names_rs.push_str(&format_array("ZNPUD_STATE_NAMES", &s_npud));
    names_rs.push_str(&format_array("ZAGENT_STATE_NAMES", &s_agent));
    fs::write(out.join("scxml_state_names.rs"), names_rs).unwrap();
}

fn parse_scxml(xml: &str) -> (String, Vec<RawState>) {
    let initial = extract_attr(xml, "initial").unwrap_or_else(|| "Idle".to_string());
    let mut states = Vec::new();
    let mut pos = 0;
    while let Some(s) = xml[pos..].find("<state ") {
        let abs = pos + s;
        let end = xml[abs..].find("</state>").unwrap() + abs;
        let blk = &xml[abs..end];
        let id = extract_attr(blk, "id").unwrap();
        let onentry_script = parse_life(blk, "onentry");
        let onexit_script = parse_life(blk, "onexit");
        let mut transitions = Vec::new();
        let mut tp = 0;
        while let Some(ts) = blk[tp..].find("<transition ") {
            let tabs = tp + ts;
            let close = blk[tabs..].find('>').unwrap() + tabs;
            let hdr = &blk[tabs..=close];
            let event = extract_attr(hdr, "event").unwrap_or_default();
            let target = extract_attr(hdr, "target").unwrap_or_else(|| id.clone());
            let (script, next) = if hdr.ends_with("/>") { (None, close + 1) } else {
                let tend = blk[close..].find("</transition>").unwrap() + close;
                let inner = &blk[close + 1..tend];
                (extract_tag(inner, "script"), tend + 13)
            };
            transitions.push(RawTransition { event, target, script });
            tp = next;
        }
        states.push(RawState { id, onentry_script, onexit_script, transitions });
        pos = end + 8;
    }
    (initial, states)
}

fn parse_life(blk: &str, tag: &str) -> Option<String> {
    let (o, c) = (format!("<{}>", tag), format!("</{}>", tag));
    let s = blk.find(&o)? + o.len();
    let e = blk[s..].find(&c)? + s;
    extract_tag(&blk[s..e], "script")
}
fn extract_attr(tag: &str, name: &str) -> Option<String> {
    let pat = format!("{}=\"", name);
    let s = tag.find(&pat)? + pat.len();
    let e = tag[s..].find('"')? + s;
    Some(tag[s..e].to_string())
}
fn extract_tag(xml: &str, tag: &str) -> Option<String> {
    let (o, c) = (format!("<{}>", tag), format!("</{}>", tag));
    let s = xml.find(&o)? + o.len();
    let e = xml[s..].find(&c)? + s;
    Some(xml[s..e].trim().to_string())
}
''',

    # 3. 更新 vspace.rs：額外在 0x6000_1000 映射一頁可寫的黑盒子遙測頁 (TELEMETRY_PAGE_VA)
    "kernel/src/arch/x86_64/vspace.rs": r'''use core::arch::asm;

pub const PTE_P: u64  = 1 << 0;
pub const PTE_W: u64  = 1 << 1;
pub const PTE_U: u64  = 1 << 2;
pub const PTE_PS: u64 = 1 << 7;

pub const SHARED_TENSOR_POOL_VA: usize = 0x0000_6000_0000;
/// 黑盒子狀態遙測頁虛擬位址（緊鄰張量池下一頁，記錄每隻服務即時所處的 SCXML State ID）
pub const TELEMETRY_PAGE_VA: usize     = 0x0000_6000_1000;
pub const PRIVATE_STACK_VA: usize      = 0x0000_7000_0000;
