use std::collections::HashMap;
use std::env;
use std::fs;
use std::path::Path;

const SCBIN_MAGIC: u32 = 0x5A4E_534D;
const ACTION_NONE: u16 = 0xFFFF;

fn compile_names(xml_path: &str) -> Vec<String> {
    println!("cargo:rerun-if-changed={}", xml_path);
    let xml = fs::read_to_string(xml_path).unwrap_or_default();
    let mut names = Vec::new();
    let mut pos = 0;
    while let Some(s) = xml[pos..].find("<state ") {
        let abs = pos + s;
        let end = xml[abs..].find('>').unwrap() + abs;
        let tag = &xml[abs..=end];
        if let Some(p) = tag.find("id=\"") {
            let st = p + 4;
            let ed = tag[st..].find('"').unwrap() + st;
            names.push(tag[st..ed].to_string());
        }
        pos = end + 1;
    }
    let _ = (SCBIN_MAGIC, ACTION_NONE, HashMap::<String, u16>::new());
    names
}

fn format_arr(name: &str, items: &[String]) -> String {
    let inner: Vec<String> = items.iter().map(|s| format!("\"{}\"", s)).collect();
    format!("pub const {}: &[&str] = &[{}];\n", name, inner.join(", "))
}

fn main() {
    let out = env::var("OUT_DIR").unwrap();
    let mut code = String::new();
    code.push_str(&format_arr("ZINIT_STATE_NAMES", &compile_names("../servers/z-init/z_init.scxml")));
    code.push_str(&format_arr("ZNPUD_STATE_NAMES", &compile_names("../servers/z-npud/z_npud.scxml")));
    code.push_str(&format_arr("ZAGENT_STATE_NAMES", &compile_names("../servers/z-agentd/z_agentd.scxml")));
    fs::write(Path::new(&out).join("scxml_state_names.rs"), code).unwrap();
}
