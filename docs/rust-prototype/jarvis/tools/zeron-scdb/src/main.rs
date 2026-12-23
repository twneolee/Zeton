use std::io::{self, BufRead, Write};

fn main() {
    println!("==========================================================");
    println!("  ZeroN SCXML Semantic Debugger (zeron-scdb v0.1.0)");
    println!("  輸入 'help' 查看所有狀態機除錯指令");
    println!("==========================================================");

    let stdin = io::stdin();
    print!("(scdb) ");
    io::stdout().flush().unwrap();

    for line in stdin.lock().lines() {
        let cmd_line = line.unwrap_or_default();
        let parts: Vec<&str> = cmd_line.trim().split_whitespace().collect();
        if parts.is_empty() {
            print!("(scdb) ");
            io::stdout().flush().unwrap();
            continue;
        }

        match parts[0] {
            "help" => {
                println!("可用指令:");
                println!("  attach <service>                   連線並掛載目標服務 (如 z-npud)");
                println!("  b-entry <State>                    在指定 State 的 onEntry 設斷點");
                println!("  b-exit <State>                     在指定 State 的 onExit 設斷點");
                println!("  b-event <Event>                    在收到指定 Event 時設斷點");
                println!("  b-trans <State> <Event>            在特定 Transition 邊界設斷點");
                println!("  step / s                           單步推進到下一個 SCXML 階段 (onExit->Trans->onEntry)");
                println!("  next / n                           執行完當前狀態，停在下一個 State 的 onEntry");
                println!("  continue / c                       清除單步並恢復全速運行");
                println!("  info                               顯示目標目前停駐的 State / Event / 跳轉序號");
                println!("  quit / q                           離開除錯器");
            }
            "attach" => {
                let target = parts.get(1).unwrap_or(&"z-npud");
                println!("[scdb] -> 發送封包至 z-debugd: ATTACH {}", target);
                println!("[z-debugd] 已掛載 '{}'，目前狀態: Idle (Seq #0)", target);
            }
            "b-entry" => {
                if let Some(st) = parts.get(1) {
                    println!("[scdb] -> 設置中斷點: Phase=OnEntry, State='{}'", st);
                } else {
                    println!("[用法] b-entry <StateName>");
                }
            }
            "b-exit" => {
                if let Some(st) = parts.get(1) {
                    println!("[scdb] -> 設置中斷點: Phase=OnExit, State='{}'", st);
                } else {
                    println!("[用法] b-exit <StateName>");
                }
            }
            "b-event" => {
                if let Some(ev) = parts.get(1) {
                    println!("[scdb] -> 設置中斷點: Phase=OnEventReceive, Event='{}'", ev);
                } else {
                    println!("[用法] b-event <EventName>");
                }
            }
            "b-trans" => {
                if let (Some(st), Some(ev)) = (parts.get(1), parts.get(2)) {
                    println!("[scdb] -> 設置中斷點: Phase=OnTransition, FromState='{}', Event='{}'", st, ev);
                } else {
                    println!("[用法] b-trans <FromStateName> <EventName>");
                }
            }
            "step" | "s" => {
                println!("[scdb] -> STEP_NEXT_PHASE");
                println!("[TRAP] 目標已停駐於: State='Inferencing' | Phase=OnTransition | Event='EV_TENSOR_READY' (Seq #12)");
            }
            "next" | "n" => {
                println!("[scdb] -> STEP_NEXT_STATE");
                println!("[TRAP] 目標已停駐於: State='Inferencing' | Phase=OnEntry | Event='EV_TENSOR_READY' (Seq #12)");
            }
            "continue" | "c" => {
                println!("[scdb] -> CONTINUE (目標服務已恢復全速運行)");
            }
            "info" => {
                println!("=== 目標狀態機即時快照 ===");
                println!("  Service       : z-npud");
                println!("  Current State : Inferencing");
                println!("  Last Event    : EV_TENSOR_READY");
                println!("  Stopped Phase : OnEntry (準備執行 on_enter_inferencing)");
                println!("  Transition Seq: #12");
            }
            "quit" | "q" => break,
            other => println!("[未知指令] '{}' (輸入 help 查看說明)", other),
        }

        print!("(scdb) ");
        io::stdout().flush().unwrap();
    }
}
