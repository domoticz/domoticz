/*
 * Netatmo WebRTC camera viewer helper.
 *
 * Netatmo's OAuth token must stay server-side. The supplied requestOffer and
 * requestTerminate callbacks should call the authenticated Netatmo endpoints
 * from a trusted backend and return the decoded JSON response.
 */
(function (root) {
	'use strict';

	const SUPPORTED_CAMERA_TYPES = new Set(['NACamera', 'NOC', 'NOC2', 'NPC']);

	function makeSessionId() {
		if (root.crypto && typeof root.crypto.randomUUID === 'function') {
			return root.crypto.randomUUID();
		}

		if (!root.crypto || typeof root.crypto.getRandomValues !== 'function') {
			throw new Error('Secure random number generation is not available');
		}

		const bytes = new Uint8Array(16);
		root.crypto.getRandomValues(bytes);
		bytes[6] = (bytes[6] & 0x0f) | 0x40;
		bytes[8] = (bytes[8] & 0x3f) | 0x80;
		const hex = Array.from(bytes, function (byte) {
			return byte.toString(16).padStart(2, '0');
		}).join('');
		return hex.slice(0, 8) + '-' + hex.slice(8, 12) + '-' + hex.slice(12, 16) + '-' +
			hex.slice(16, 20) + '-' + hex.slice(20);
	}

	function waitForIceGathering(peerConnection, timeoutMs) {
		if (peerConnection.iceGatheringState === 'complete') {
			return Promise.resolve();
		}

		return new Promise(function (resolve, reject) {
			const timeout = setTimeout(function () {
				peerConnection.removeEventListener('icegatheringstatechange', onStateChange);
				reject(new Error('Timed out gathering ICE candidates for Netatmo'));
			}, timeoutMs);

			function onStateChange() {
				if (peerConnection.iceGatheringState === 'complete') {
					clearTimeout(timeout);
					peerConnection.removeEventListener('icegatheringstatechange', onStateChange);
					resolve();
				}
			}

			peerConnection.addEventListener('icegatheringstatechange', onStateChange);
		});
	}

	class NetatmoWebRTC {
		/*
		 * cameraType must be one of NACamera, NOC, NOC2, or NPC.
		 * requestOffer(request) sends {home_id, device_id, sdp, session_id} to
		 * POST api/webrtc/offer and returns its parsed JSON response.
		 * requestTerminate(request) sends {home_id, device_id, session_id, tag_id}
		 * to POST api/webrtc/terminate and returns its parsed JSON response.
		 */
		constructor(options) {
			if (!options || !SUPPORTED_CAMERA_TYPES.has(options.cameraType)) {
				throw new Error('Unsupported Netatmo WebRTC camera type');
			}
			if (!options.homeId || !options.deviceId || !options.videoElement) {
				throw new Error('Netatmo WebRTC requires homeId, deviceId, and videoElement');
			}
			if (typeof options.requestOffer !== 'function' || typeof options.requestTerminate !== 'function') {
				throw new Error('Netatmo WebRTC requires trusted offer and terminate request callbacks');
			}

			this.homeId = options.homeId;
			this.deviceId = options.deviceId;
			this.videoElement = options.videoElement;
			this.requestOffer = options.requestOffer;
			this.requestTerminate = options.requestTerminate;
			this.peerConnection = null;
			this.stream = null;
			this.remoteStream = null;
		}

		async start() {
			if (this.peerConnection) {
				throw new Error('Netatmo WebRTC stream is already started');
			}

			const peerConnection = new RTCPeerConnection({ sdpSemantics: 'unified-plan' });
			this.peerConnection = peerConnection;
			peerConnection.addTransceiver('video', { direction: 'recvonly' });
			peerConnection.addTransceiver('audio', { direction: 'recvonly' });

			peerConnection.addEventListener('track', (event) => {
				if (!this.remoteStream) {
					this.remoteStream = new MediaStream();
					this.videoElement.srcObject = this.remoteStream;
				}
				if (!this.remoteStream.getTracks().some((track) => track.id === event.track.id)) {
					this.remoteStream.addTrack(event.track);
				}
				this.videoElement.play().catch(function () {
					// The UI can offer a play control when browser autoplay is blocked.
				});
			});

			try {
				const offer = await peerConnection.createOffer();
				await peerConnection.setLocalDescription(offer);
				// Netatmo requires a complete SDP offer (ICE gathering is not trickled).
				await waitForIceGathering(peerConnection, 15000);

				const sessionId = makeSessionId();
				const response = await this.requestOffer({
					home_id: this.homeId,
					device_id: this.deviceId,
					sdp: peerConnection.localDescription.sdp,
					session_id: sessionId
				});
				const body = response && response.body;
				if (!body || body.status !== 'ok') {
					const detail = body && body.error && body.error.message;
					throw new Error(detail || 'Netatmo rejected the WebRTC offer');
				}
				if (body.session_id && body.session_id !== sessionId) {
					throw new Error('Netatmo returned a mismatched WebRTC session id');
				}
				if (typeof body.tag_id !== 'string' || typeof body.sdpAnswer !== 'string' || !body.sdpAnswer) {
					throw new Error('Netatmo WebRTC answer is missing tag_id or sdpAnswer');
				}

				this.stream = { session_id: sessionId, tag_id: body.tag_id };
				await peerConnection.setRemoteDescription({ type: 'answer', sdp: body.sdpAnswer });
				return this.stream;
			} catch (error) {
				await this.stop();
				throw error;
			}
		}

		async stop() {
			const activeStream = this.stream;
			this.stream = null;

			if (this.peerConnection) {
				this.peerConnection.close();
				this.peerConnection = null;
			}
			if (this.remoteStream) {
				this.remoteStream.getTracks().forEach((track) => track.stop());
				this.remoteStream = null;
			}
			if (this.videoElement) {
				this.videoElement.pause();
				this.videoElement.srcObject = null;
			}

			if (activeStream) {
				await this.requestTerminate({
					home_id: this.homeId,
					device_id: this.deviceId,
					session_id: activeStream.session_id,
					tag_id: activeStream.tag_id
				});
			}
		}
	}

	root.NetatmoWebRTC = NetatmoWebRTC;
})(typeof window !== 'undefined' ? window : globalThis);
