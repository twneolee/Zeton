#![no_std]
use core::sync::atomic::{AtomicU16, Ordering};

pub const SCBIN_MAGIC: u32 = 0x5A4E_534D;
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
    rules: &'a [TransitionRule],
    telemetry_slot: Option<&'a AtomicU16>,
}

impl<'a> ScxmlRunner<'a> {
    pub fn from_scbin(scbin: &'a [u8], telemetry_slot: Option<&'a AtomicU16>) -> Result<Self, &'static str> {
        if scbin.len() < 12 { return Err("SCBIN header too short"); }
        let magic = u32::from_le_bytes([scbin[0], scbin[1], scbin[2], scbin[3]]);
        if magic != SCBIN_MAGIC { return Err("Invalid SCBIN magic"); }
        let initial_state = u16::from_le_bytes([scbin[6], scbin[7]]);
        let rule_count    = u16::from_le_bytes([scbin[10], scbin[11]]) as usize;
        let rules_bytes   = &scbin[12..];
        if rules_bytes.len() < rule_count * core::mem::size_of::<TransitionRule>() {
            return Err("SCBIN truncated");
        }
        let rules = unsafe {
            core::slice::from_raw_parts(rules_bytes.as_ptr() as *const TransitionRule, rule_count)
        };
        if let Some(slot) = telemetry_slot { slot.store(initial_state, Ordering::Release); }
        Ok(Self { current_state: initial_state, rules, telemetry_slot })
    }

    pub fn dispatch<F>(&mut self, event: u16, mut exec_action: F) -> bool
    where F: FnMut(u16, u16) {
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
                self.current_state = to;
                if let Some(slot) = self.telemetry_slot { slot.store(to, Ordering::Release); }
                if entr_a < ACTION_BRK { exec_action(entr_a, to); }
                return true;
            }
        }
        false
    }
}
