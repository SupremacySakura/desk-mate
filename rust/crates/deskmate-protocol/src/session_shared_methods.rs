/// Read-only getters forwarded directly to the inner `EndpointCore`.
macro_rules! dm_core_getters {
    ($($name:ident -> $ret:ty),* $(,)?) => {
        $(
            #[must_use]
            pub const fn $name(&self) -> $ret {
                self.core.$name()
            }
        )*
    };
}

/// ByteIo / boundary accessors shared by both session roles.
macro_rules! dm_io_boundary_accessors {
    () => {
        pub fn io(&self) -> &I {
            &self.io
        }

        pub fn io_mut(&mut self) -> &mut I {
            &mut self.io
        }

        pub fn boundary(&self) -> &B {
            &self.boundary
        }

        pub fn boundary_mut(&mut self) -> &mut B {
            &mut self.boundary
        }
    };
}

/// Methods whose bodies are identical across Host and Device sessions.
macro_rules! dm_common_session_methods {
    () => {
        pub fn stop(&mut self) {
            self.request_stop();
            self.complete_stop();
        }

        #[must_use]
        pub const fn reconfiguration(&self) -> Option<&crate::session::ReconfigurationStatus> {
            self.reconfiguration.as_ref()
        }

        #[must_use]
        pub const fn clock_estimate(&self) -> Option<&crate::lifecycle::ClockEstimate> {
            self.clock_estimator.estimate()
        }

        #[must_use]
        pub const fn work_mode(&self) -> crate::protocol::WorkMode {
            self.work_mode
        }

        #[must_use]
        pub const fn stream_quality(&self) -> crate::protocol::StreamQualityMessage {
            self.stream_quality
        }

        #[must_use]
        pub const fn tablet_target_info(
            &self,
        ) -> Option<&crate::protocol::TabletTargetInfoMessage> {
            self.tablet_target_info.as_ref()
        }

        #[must_use]
        pub const fn color_profile(&self) -> crate::protocol::ColorProfileMessage {
            self.core.color_profile()
        }

        #[must_use]
        pub const fn color_profile_revision(&self) -> u64 {
            self.core.color_profile_revision()
        }

        #[must_use]
        pub const fn lan_video_config(&self) -> Option<&crate::protocol::LanVideoConfigMessage> {
            self.core.lan_video_config()
        }

        #[must_use]
        pub const fn lan_video_config_revision(&self) -> u64 {
            self.core.lan_video_config_revision()
        }

        #[must_use]
        pub const fn last_lan_transport_feedback(
            &self,
        ) -> Option<&crate::protocol::LanTransportFeedbackMessage> {
            self.core.last_lan_transport_feedback()
        }

        pub fn take_touch_bar_messages(&mut self) -> Vec<crate::session::ReceivedTouchBarMessage> {
            std::mem::take(&mut self.received_touch_bar_messages)
        }

        pub fn take_clipboard_texts(&mut self) -> Vec<crate::session::ReceivedClipboardText> {
            self.core.take_clipboard_texts()
        }

        pub fn take_color_profile_messages(&mut self) -> Vec<crate::protocol::ColorProfileMessage> {
            self.core.take_color_profile_messages()
        }

        pub fn take_mic_control_messages(&mut self) -> Vec<MicControlMessage> {
            self.core.take_mic_control_messages()
        }

        pub fn take_lan_video_config_messages(
            &mut self,
        ) -> Vec<crate::protocol::LanVideoConfigMessage> {
            self.core.take_lan_video_config_messages()
        }

        pub fn take_lan_transport_feedback_messages(
            &mut self,
        ) -> Vec<crate::protocol::LanTransportFeedbackMessage> {
            self.core.take_lan_transport_feedback_messages()
        }

        pub fn take_session_readiness_messages(
            &mut self,
        ) -> Vec<crate::protocol::SessionReadinessMessage> {
            std::mem::take(&mut self.readiness_messages)
        }

        pub fn take_input_share_control_messages(
            &mut self,
        ) -> Vec<crate::protocol::InputShareControlMessage> {
            std::mem::take(&mut self.input_share_control_messages)
        }

        pub fn send_touch_bar_message(
            &mut self,
            opcode: crate::protocol::ControlOpcode,
            body: &[u8],
        ) -> crate::session::SessionCommandStatus {
            let Some(config_id) = self.core.negotiated_stream().map(|s| s.config_id) else {
                return crate::session::SessionCommandStatus::InvalidState;
            };
            if self.core.is_terminal()
                || self.core.state() != crate::session::SessionState::Streaming
            {
                return crate::session::SessionCommandStatus::InvalidState;
            }
            if !crate::protocol::is_touch_bar_opcode(opcode)
                || body.len() > crate::protocol::K_MAX_NON_VIDEO_PAYLOAD - 10
            {
                return crate::session::SessionCommandStatus::InvalidArgument;
            }
            self.queue_control(opcode, 0, config_id, body.to_vec(), 0);
            crate::session::SessionCommandStatus::Ok
        }

        pub fn send_session_readiness(
            &mut self,
            message: &crate::protocol::SessionReadinessMessage,
        ) -> crate::session::SessionCommandStatus {
            let Some(config_id) = self.core.negotiated_stream().map(|s| s.config_id) else {
                return crate::session::SessionCommandStatus::InvalidState;
            };
            if self.core.is_terminal() || !self.readiness_feedback_negotiated() {
                return crate::session::SessionCommandStatus::InvalidState;
            }
            if !matches!(
                self.core.state(),
                crate::session::SessionState::Streaming
                    | crate::session::SessionState::AwaitingFirstIdr
                    | crate::session::SessionState::Reconfiguring
                    | crate::session::SessionState::Paused
            ) {
                return crate::session::SessionCommandStatus::InvalidState;
            }
            let Ok(body) = crate::protocol::encode_session_readiness(message) else {
                return crate::session::SessionCommandStatus::InvalidArgument;
            };
            self.queue_control(
                crate::protocol::ControlOpcode::SessionReadiness,
                0,
                config_id,
                body,
                0,
            );
            crate::session::SessionCommandStatus::Ok
        }

        pub fn send_input_share_control(
            &mut self,
            message: &crate::protocol::InputShareControlMessage,
        ) -> crate::session::SessionCommandStatus {
            let Some(config_id) = self.core.negotiated_stream().map(|s| s.config_id) else {
                return crate::session::SessionCommandStatus::InvalidState;
            };
            if self.core.is_terminal() || !self.input_share_negotiated() {
                return crate::session::SessionCommandStatus::InvalidState;
            }
            if !matches!(
                self.core.state(),
                crate::session::SessionState::Streaming
                    | crate::session::SessionState::AwaitingFirstIdr
                    | crate::session::SessionState::Reconfiguring
                    | crate::session::SessionState::Paused
            ) {
                return crate::session::SessionCommandStatus::InvalidState;
            }
            let Ok(body) = crate::protocol::encode_input_share_control(message) else {
                return crate::session::SessionCommandStatus::InvalidArgument;
            };
            self.queue_control(
                crate::protocol::ControlOpcode::InputShareControl,
                0,
                config_id,
                body,
                0,
            );
            crate::session::SessionCommandStatus::Ok
        }
    };
}

pub(crate) use {dm_common_session_methods, dm_core_getters, dm_io_boundary_accessors};
