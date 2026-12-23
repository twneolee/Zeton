pub fn dispatch_with_debug<Ctx>(
    current_state: &mut StateId,
    event_id: EventId,
    rules: &[TransitionRule],
    on_exit_actions: &[fn(&mut Ctx)],
    on_entry_actions: &[fn(&mut Ctx)],
    ctx: &mut Ctx,
    dbg: &mut ScxmlDebugControlBlock,
) {
    // [鉤子 1] 剛收到 Event
    dbg.check_and_trap(ScxmlPhase::OnEventReceive, *current_state, event_id);

    for rule in rules {
        if rule.from_state == *current_state && rule.event_id == event_id {
            // [鉤子 2] 即將離開舊 State (onExit)
            dbg.check_and_trap(ScxmlPhase::OnExit, *current_state, event_id);
            if let Some(exit_fn) = on_exit_actions.get(*current_state as usize) {
                exit_fn(ctx);
            }

            // [鉤子 3] 正在跨越特定 Transition 邊界
            dbg.check_and_trap(ScxmlPhase::OnTransition, rule.to_state, event_id);
            *current_state = rule.to_state;
            dbg.transition_seq += 1;

            // [鉤子 4] 剛踏入新 State，即將執行業務邏輯 (onEntry)
            dbg.check_and_trap(ScxmlPhase::OnEntry, *current_state, event_id);
            if let Some(entry_fn) = on_entry_actions.get(rule.on_entry_action as usize) {
                entry_fn(ctx);
            }
            break;
        }
    }
}
