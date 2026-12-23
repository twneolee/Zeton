cargo run --manifest-path tools/zeron-scxmlc/Cargo.toml -- compile \
    --input exp_npud_flow.scxml \
    --symbols npud.actions.json \
    --output exp_npud_flow.scbin
