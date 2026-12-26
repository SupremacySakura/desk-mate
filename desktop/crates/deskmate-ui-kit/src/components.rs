use crate::icons::glyph;
use crate::theme::{Palette, Radii};
use gpui::{
    div, px, AnimationExt, App, Div, ElementId, FontWeight, Hsla, InteractiveElement,
    IntoElement, ParentElement, SharedString, SpringAnimation, SpringConfig, Stateful,
    StatefulInteractiveElement, Styled, Window,
};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Tone {
    Neutral,
    Accent,
    Positive,
    Warning,
    Danger,
}

impl Tone {
    pub fn colors(self, p: &Palette) -> (Hsla, Hsla, Hsla) {
        // (bg, fg, dot)
        match self {
            Tone::Neutral => (p.well, p.text2, p.text3),
            Tone::Accent => (p.accent_soft, p.accent_deep, p.accent),
            Tone::Positive => (p.success_soft, p.success_text, p.success),
            Tone::Warning => (p.warning_soft, p.warning, p.warning),
            Tone::Danger => (p.danger_soft, p.danger, p.danger),
        }
    }
}

/// 1:1 `oinkCard` container (`card` bg, r16, 1px `line` border, zero internal padding for flush hairlines).
pub fn oink_card(p: &Palette) -> Div {
    div()
        .bg(p.card)
        .rounded(Radii::SETTINGS_CARD)
        .border_1()
        .border_color(p.line)
        .overflow_hidden()
        .flex()
        .flex_col()
}

/// Leading-inset hairline divider matching `HostWindowSettings.swift`.
pub fn hairline_divider(p: &Palette) -> Div {
    div().w_full().pl(px(16.0)).child(div().w_full().h(px(1.0)).bg(p.line))
}

/// 1:1 `StudioStatusBadge`: borderless pill with 6px dot and `11px Medium` label.
pub fn status_badge(p: &Palette, tone: Tone, text: impl Into<SharedString>) -> Div {
    let (bg, fg, dot) = tone.colors(p);
    div()
        .flex()
        .items_center()
        .gap(px(5.5))
        .px(px(9.0))
        .py(px(3.5))
        .rounded(Radii::PILL)
        .bg(bg)
        .text_size(px(11.0))
        .font_weight(FontWeight::MEDIUM)
        .text_color(fg)
        .whitespace_nowrap()
        .child(div().size(px(6.0)).rounded(Radii::PILL).bg(dot))
        .child(text.into())
}

/// 1:1 `StudioPrimaryButtonStyle`: inverted solid pill (`#1B1C22` light / `#EEEEF0` dark), `12px Semibold`.
pub fn primary_button(
    id: impl Into<ElementId>,
    p: &Palette,
    label: impl Into<SharedString>,
    reduced_motion: bool,
) -> Stateful<Div> {
    let active_opacity = if reduced_motion { 1.0 } else { 0.86 };
    div()
        .id(id)
        .flex()
        .items_center()
        .justify_center()
        .px(px(13.0))
        .py(px(6.5))
        .rounded(Radii::CONTROL)
        .bg(p.inv)
        .text_size(px(12.0))
        .font_weight(FontWeight::SEMIBOLD)
        .text_color(p.on_inv)
        .cursor_pointer()
        .whitespace_nowrap()
        .hover(move |s| s.opacity(0.92))
        .active(move |s| s.opacity(active_opacity))
        .child(label.into())
}

/// 1:1 `StudioSecondaryButtonStyle`: `card` fill + 1px `line2` hairline, `12px Medium`.
pub fn secondary_button(
    id: impl Into<ElementId>,
    p: &Palette,
    label: impl Into<SharedString>,
    reduced_motion: bool,
) -> Stateful<Div> {
    let hover_bg = p.hover;
    let active_opacity = if reduced_motion { 1.0 } else { 0.90 };
    div()
        .id(id)
        .flex()
        .items_center()
        .justify_center()
        .px(px(12.0))
        .py(px(6.0))
        .rounded(Radii::CONTROL)
        .bg(p.card)
        .border_1()
        .border_color(p.line2)
        .text_size(px(12.0))
        .font_weight(FontWeight::MEDIUM)
        .text_color(p.text)
        .cursor_pointer()
        .whitespace_nowrap()
        .hover(move |s| s.bg(hover_bg))
        .active(move |s| s.opacity(active_opacity))
        .child(label.into())
}

/// 1:1 `StudioFlatActionStyle` (`12px Medium`).
pub fn flat_action_button(
    id: impl Into<ElementId>,
    p: &Palette,
    label: impl Into<SharedString>,
) -> Stateful<Div> {
    let hover_bg = p.hover;
    div()
        .id(id)
        .px(px(8.0))
        .py(px(5.0))
        .rounded(px(8.0))
        .text_size(px(12.0))
        .font_weight(FontWeight::MEDIUM)
        .text_color(p.text2)
        .cursor_pointer()
        .whitespace_nowrap()
        .hover(move |s| s.bg(hover_bg).text_color(p.text))
        .child(label.into())
}

/// Compact square icon button for toolbars and floating panels.
pub fn icon_button(
    id: impl Into<ElementId>,
    p: &Palette,
    icon_name: &str,
    btn_size: gpui::Pixels,
    fg: Hsla,
) -> Stateful<Div> {
    let hover_bg = p.hover;
    let active_bg = p.fill;
    div()
        .id(id)
        .size(btn_size)
        .flex()
        .items_center()
        .justify_center()
        .rounded(px(7.0))
        .cursor_pointer()
        .hover(move |s| s.bg(hover_bg))
        .active(move |s| s.bg(active_bg))
        .child(glyph(icon_name, px(13.0), fg))
}

/// 1:1 `StudioSegmentBar` + `StudioSegmentOption`.
pub fn segment_bar(p: &Palette) -> Div {
    div()
        .flex()
        .items_center()
        .gap(px(2.0))
        .p(px(3.0))
        .rounded(px(11.0))
        .bg(p.well)
}

pub fn segment_option<T: Copy + Eq + 'static>(
    id: impl Into<ElementId>,
    p: &Palette,
    label: impl Into<SharedString>,
    value: T,
    active: bool,
    expand: bool,
    on_select: impl Fn(T, &mut Window, &mut App) + 'static,
) -> Stateful<Div> {
    let bg = if active { p.card } else { gpui::transparent_black() };
    let border = if active { p.line } else { gpui::transparent_black() };
    let fg = if active { p.text } else { p.text2 };
    let weight = if active {
        FontWeight::SEMIBOLD
    } else {
        FontWeight::MEDIUM
    };
    let hover_bg = if active { p.card } else { p.hover };
    let mut el = div()
        .id(id)
        .px(px(if expand { 6.0 } else { 12.0 }))
        .py(px(5.0))
        .rounded(px(8.0))
        .bg(bg)
        .border_1()
        .border_color(border)
        .text_size(px(12.0))
        .font_weight(weight)
        .text_color(fg)
        .cursor_pointer()
        .whitespace_nowrap()
        .flex()
        .items_center()
        .justify_center()
        .hover(move |s| s.bg(hover_bg))
        .on_click(move |_ev, window, cx| on_select(value, window, cx))
        .child(label.into());
    if expand {
        el = el.flex_1();
    }
    el
}

fn lerp_hsla(a: Hsla, b: Hsla, t: f32) -> Hsla {
    let t = t.clamp(0.0, 1.0);
    // Linearly blend via RGB-ish components for smooth neutral-to-accent transition without hue spin.
    let mut dh = b.h - a.h;
    if dh > 0.5 {
        dh -= 1.0;
    } else if dh < -0.5 {
        dh += 1.0;
    }
    Hsla {
        h: (a.h + dh * t).rem_euclid(1.0),
        s: a.s + (b.s - a.s) * t,
        l: a.l + (b.l - a.l) * t,
        a: a.a + (b.a - a.a) * t,
    }
}

/// 1:1 `StudioHairlineToggle` (`40×24` capsule track, `18×18` white knob, dynamic Oink `accent`).
/// Uses an interruptible critically-damped GPUI spring (`~180ms`) for smooth knob slide + track tint.
pub fn hairline_toggle(
    id: impl Into<ElementId>,
    p: &Palette,
    is_on: bool,
    reduced_motion: bool,
) -> Stateful<Div> {
    let el_id: ElementId = id.into();
    let off_bg = p.fill;
    let on_bg = p.accent;
    let active_opacity = if reduced_motion { 1.0 } else { 0.88 };
    let target = if is_on { 1.0_f32 } else { 0.0_f32 };

    let inner = if reduced_motion {
        let track_bg = if is_on { on_bg } else { off_bg };
        let knob_left = if is_on { px(19.0) } else { px(3.0) };
        div()
            .w(px(40.0))
            .h(px(24.0))
            .rounded(Radii::PILL)
            .bg(track_bg)
            .relative()
            .child(
                div()
                    .size(px(18.0))
                    .rounded(Radii::PILL)
                    .bg(gpui::white())
                    .absolute()
                    .top(px(3.0))
                    .left(knob_left),
            )
            .into_any_element()
    } else {
        let spring_id = ElementId::Name(SharedString::from(format!("toggle-spring-{el_id:?}")));
        let anim = SpringAnimation::new(SpringConfig::new(420.0, 38.0, 1.0))
            .to(target)
            .with_epsilon(0.005);
        div()
            .w(px(40.0))
            .h(px(24.0))
            .rounded(Radii::PILL)
            .relative()
            .with_spring(spring_id, anim, move |track, t| {
                let p_t = t.clamp(0.0, 1.0);
                let knob_left = 3.0 + 16.0 * p_t;
                track.bg(lerp_hsla(off_bg, on_bg, p_t)).child(
                    div()
                        .size(px(18.0))
                        .rounded(Radii::PILL)
                        .bg(gpui::white())
                        .absolute()
                        .top(px(3.0))
                        .left(px(knob_left)),
                )
            })
            .into_any_element()
    };

    div()
        .id(el_id)
        .w(px(40.0))
        .h(px(24.0))
        .flex_none()
        .cursor_pointer()
        .active(move |s| s.opacity(active_opacity))
        .child(inner)
}
