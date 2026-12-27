//! Pure-Rust mobile domain logic shared by Android and HarmonyOS clients
//! (zero external crate dependencies).

pub mod cabi;
pub mod canvas_gesture;
pub mod connection_diagnostics;
pub mod default_connect_mode;
pub mod display_transition;
pub mod display_watchdog;
pub mod input_share_consent;
pub mod mic_session_gate;
pub mod mini_json;
pub mod mobile_workspace;
pub mod pen_routing;
pub mod pressure_curve;
pub mod tablet_express_keys;
pub mod touch_bar_scenes;
pub mod vibe_coding;
pub mod vibe_ptt;

/// Smoke test helper mapping raw stylus pressure `[0.0, 1.0]` through a clamped gamma curve.
pub fn pressure_curve_smoke(raw: f32, gamma: f32) -> f32 {
    if !raw.is_finite() {
        return 0.0;
    }
    let clamped = raw.clamp(0.0, 1.0);
    let effective_gamma = if gamma.is_finite() && gamma > 0.0 {
        gamma
    } else {
        1.0
    };
    clamped.powf(effective_gamma)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn pressure_curve_smoke_clamps_and_applies_gamma() {
        assert_eq!(pressure_curve_smoke(-0.5, 2.0), 0.0);
        assert_eq!(pressure_curve_smoke(1.5, 2.0), 1.0);
        assert_eq!(pressure_curve_smoke(f32::NAN, 2.0), 0.0);
        assert!((pressure_curve_smoke(0.5, 2.0) - 0.25).abs() < 1e-6);
        assert!((pressure_curve_smoke(0.5, 0.0) - 0.5).abs() < 1e-6);
    }
}
