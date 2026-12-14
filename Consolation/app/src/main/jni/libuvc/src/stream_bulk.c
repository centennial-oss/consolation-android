/*********************************************************************
 * Bulk streaming transfer setup and payload processing (libuvc stream path).
 *********************************************************************/

#include <assert.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#ifdef __ANDROID__
#include <android/log.h>
#include <sys/system_properties.h>
#endif

#include <libusb/libusb_prealloc.h>
#include "libuvc/stream_log.h"
#include "libuvc/libuvc.h"
#include "libuvc/libuvc_internal.h"
#include "libuvc/stream_internal.h"

/*
 * A UVC bulk payload is a header followed by image data.  It ends with a
 * short packet, or on reaching dwMaxPayloadTransferSize; nothing says it has
 * to fit one transfer.  Devices that put a whole frame (or a large part of
 * one) in a payload would otherwise deliver nothing until all of it had
 * crossed the bus, so transfers are kept small and a payload is followed
 * across as many of them as it takes: the header comes off the first one,
 * the rest is appended as it lands.
 */

/** @internal
 * @brief First transfer of a payload: take its header.
 *
 * @return Length of the header.  Sets bulk_payload_skip when the payload's
 * data is not wanted.
 */
static size_t _uvc_bulk_payload_begin(uvc_stream_handle_t *strmh,
		const uint8_t *payload, size_t const len) {
	const size_t header_len = payload[0];
	size_t variable_offset = 2;
	uint8_t header_info;
	size_t data_len;

	if (UNLIKELY(!strmh->outbuf)) {
		_uvc_diag_mjpeg_drop(strmh, "slot-exhausted");
		strmh->bulk_payload_skip = 1;
		return 0;
	}

	if (UNLIKELY(header_len > len)) {
		strmh->bfh_err |= UVC_STREAM_ERR;
		UVC_DEBUG("bogus packet: actual_len=%zd, header_len=%zd\n", len, header_len);
		strmh->bulk_payload_skip = 1;
		return 0;
	}

	data_len = len - header_len;

	if (UNLIKELY(header_len < 2)) {
		/* no status bits; never append past a held EOI */
		if (_uvc_mjpeg_eoi_pending(strmh))
			strmh->bulk_payload_skip = 1;
		return header_len;
	}

	//  @todo we should be checking the end-of-header bit
	header_info = payload[1];
	strmh->bulk_payload_bfh = header_info;

	if (!strmh->diag_logged_first_payload) {
		LOGI("startup-diag:libuvc bulk first-hdr HLE=0x%02x BFH=0x%02x "
			"(ERR=%d EOF=%d PTS=%d SCR=%d FID=%d) data_len=%zu",
			(unsigned)header_len,
			(unsigned)header_info,
			!!(header_info & UVC_STREAM_ERR),
			!!(header_info & UVC_STREAM_EOF),
			!!(header_info & UVC_STREAM_PTS),
			!!(header_info & UVC_STREAM_SCR),
			!!(header_info & UVC_STREAM_FID),
			data_len);
	}

	/* Tail of a frame already published on its EOI marker: ignore. */
	if (_uvc_mjpeg_payload_after_eoi(strmh, header_info,
			payload + header_len, data_len)) {
		strmh->bulk_payload_skip = 1;
		return header_len;
	}

	if ((strmh->fid != (header_info & UVC_STREAM_FID)) && strmh->got_bytes) {
		/* The frame ID bit was flipped, but we have image data sitting
			around from prior transfers. This means the camera didn't send
			an EOF for the last transfer of the previous frame. */
		_uvc_swap_buffers(strmh, "bulk-fid");
	}

	strmh->fid = header_info & UVC_STREAM_FID;

	if (UNLIKELY(header_info & UVC_STREAM_ERR)) {
		/* A BFH ERR bit in a completed bulk payload is a device stream
		 * condition, not a USB endpoint halt. Do not issue synchronous
		 * control transfers from this hot path; true endpoint halts are
		 * reported separately as LIBUSB_TRANSFER_STALL.
		 * Per UVC 1.5 2.4.3.3 the frame is damaged: mark it so it is
		 * dropped at publish instead of decoded with a hole. */
		if (strmh->got_bytes || data_len)
			strmh->bfh_err |= UVC_STREAM_ERR;
		strmh->diag_bfh_err_packets++;
		if (strmh->diag_bfh_err_packets == 1
				|| !(strmh->diag_bfh_err_packets % 1000)) {
			LOGI("libuvc bulk ERR bit set in payload header count=%u "
				"(before_first_payload=%d got_bytes=%zu data_len=%zu)",
				strmh->diag_bfh_err_packets,
				!strmh->first_video_payload_received,
				strmh->got_bytes, data_len);
		}
	}

	if (header_info & UVC_STREAM_PTS) {
		// XXX saki some camera may send broken packet or failed to receive all data
		if (LIKELY(variable_offset + 4 <= header_len)) {
			strmh->pts = DW_TO_INT(payload + variable_offset);
			variable_offset += 4;
		} else {
			MARK("bogus packet: header info has UVC_STREAM_PTS, but no data");
			strmh->pts = 0;
		}
	}

	if (header_info & UVC_STREAM_SCR) {
		// @todo read the SOF token counter
		// XXX saki some camera may send broken packet or failed to receive all data
		if (LIKELY(variable_offset + 4 <= header_len)) {
			strmh->last_scr = DW_TO_INT(payload + variable_offset);
			variable_offset += 4;
		} else {
			MARK("bogus packet: header info has UVC_STREAM_SCR, but no data");
			strmh->last_scr = 0;
		}
	}

	return header_len;
}

/** @internal
 * @brief Append image bytes of the open payload to the frame under assembly.
 *
 * @param more_coming The payload continues in the next transfer.
 */
static void _uvc_bulk_payload_data(uvc_stream_handle_t *strmh,
		const uint8_t *data, size_t const data_len, int more_coming) {
	if (UNLIKELY(!strmh->outbuf)) {
		/* The frame before this one was published at this payload's header
		 * and no pool slot was free to start the next. */
		_uvc_diag_mjpeg_drop(strmh, "slot-exhausted");
		strmh->bulk_payload_skip = 1;
		return;
	}

	strmh->bulk_payload_has_data = 1;
	strmh->first_video_payload_received = 1;
	_uvc_diag_first_payload(strmh, data_len, "bulk");

	/* Last chunk may fill exactly to size_buf; strict `<` falsely set ERR and dropped it. */
	if (UNLIKELY(strmh->bulk_payload_overflow
			|| strmh->got_bytes + data_len > strmh->size_buf)) {
		/* Once a piece has not fit, later ones would land out of place. */
		strmh->bulk_payload_overflow = 1;
		strmh->bfh_err |= UVC_STREAM_ERR;
		return;
	}

	memcpy(strmh->outbuf + strmh->got_bytes, data, data_len);
	strmh->got_bytes += data_len;
	_uvc_note_frame_data(strmh);
	/* The end of the payload does its own bookkeeping, end-of-image check
	 * included; until then, let anyone decoding ahead see the new bytes. */
	if (more_coming)
		_uvc_mjpeg_note_partial_append(strmh);
}

/** @internal
 * @brief The open payload is complete: act on what its header said.
 *
 * Frames are only ever published from here (or from the next payload's
 * header), never from the middle of a payload.
 */
static void _uvc_bulk_payload_end(uvc_stream_handle_t *strmh) {
	const uint8_t header_info = strmh->bulk_payload_bfh;

	strmh->bulk_payload_open = 0;
	if (strmh->bulk_payload_skip)
		return;

	if (!strmh->bulk_payload_has_data) {
		/* A header with nothing behind it.  Some devices end a frame this
		 * way, the EOF bit arriving after the last image bytes: publish
		 * now, as ISO does, rather than at the next frame's FID flip a
		 * frame interval later.  (The trailer of an MJPEG frame held on
		 * its EOI marker never gets here: the header took it.) */
		if ((header_info & UVC_STREAM_EOF) && strmh->got_bytes)
			_uvc_swap_buffers(strmh, "bulk-eof-empty");
		return;
	}

	if (LIKELY(!strmh->bulk_payload_overflow)
			&& _uvc_mjpeg_note_payload_append(strmh)) {
		_uvc_mjpeg_publish_on_eoi(strmh, header_info, "bulk-eoi");
		return;
	}

	if (header_info & UVC_STREAM_EOF/*(1 << 1)*/) {
		// The EOF bit is set, so publish the complete frame
		_uvc_swap_buffers(strmh, "bulk-eof");
	}
}

/** @internal
 * @brief Process a completed bulk transfer
 *
 * @param buf Contents of the transfer
 * @param len Bytes received
 * @param capacity Bytes asked for; receiving fewer means a short packet
 * ended the transfer, and with it the payload
 */
void _uvc_process_bulk_transfer(uvc_stream_handle_t *strmh, const uint8_t *buf,
		size_t const len, size_t const capacity) {
	const int first = !strmh->bulk_payload_open;
	const uint8_t *data = buf;
	size_t data_len = len;
	int ends;

	if (first) {
		// ignore empty transfers between payloads
		if (UNLIKELY(!buf || !len))
			return;
		strmh->bulk_payload_open = 1;
		strmh->bulk_payload_skip = 0;
		strmh->bulk_payload_bfh = 0;
		strmh->bulk_payload_has_data = 0;
		strmh->bulk_payload_overflow = 0;
		strmh->bulk_payload_bytes = 0;
	}

	strmh->bulk_payload_bytes += len;
	ends = len < capacity
		|| (strmh->bulk_max_payload
			&& strmh->bulk_payload_bytes >= strmh->bulk_max_payload);

	if (first) {
		const size_t header_len = _uvc_bulk_payload_begin(strmh, buf, len);

		data += header_len;
		data_len -= header_len;
	}

	if (LIKELY(!strmh->bulk_payload_skip && data_len > 0))
		_uvc_bulk_payload_data(strmh, data, data_len, !ends);

	if (ends)
		_uvc_bulk_payload_end(strmh);
}

/** @internal
 * @brief A bulk transfer came back with an error instead of data.
 *
 * Whatever it would have carried is lost.  If that was part of a payload,
 * the frame has a hole and the transfers that follow are the headerless
 * remainder of that payload: drop the frame and skip to the payload's end.
 * That holds just the same when it was the payload's first transfer, the one
 * with the header, as long as some of it arrived: a transfer that failed
 * empty between payloads lost nothing.
 */
void _uvc_bulk_transfer_failed(uvc_stream_handle_t *strmh,
		const struct libusb_transfer *transfer) {
	if (!transfer || transfer->num_iso_packets)
		return;

	if (!strmh->bulk_payload_open) {
		if (transfer->actual_length <= 0
				|| transfer->status == LIBUSB_TRANSFER_STALL)
			return;
		/* A payload began in this transfer and its header went with it. */
		strmh->bulk_payload_open = 1;
		strmh->bulk_payload_skip = 0;	/* set below, after the frame is marked */
		strmh->bulk_payload_bfh = 0;
		strmh->bulk_payload_has_data = 0;
		strmh->bulk_payload_overflow = 0;
		strmh->bulk_payload_bytes = 0;
	}

	if (!strmh->bulk_payload_skip && strmh->got_bytes)
		strmh->bfh_err |= UVC_STREAM_ERR;

	if (transfer->status == LIBUSB_TRANSFER_STALL) {
		/* Clearing the halt restarts the pipe: the device begins again
		 * with a header. */
		strmh->bulk_payload_open = 0;
		return;
	}
	strmh->bulk_payload_skip = 1;
	if (transfer->actual_length > 0)
		strmh->bulk_payload_bytes += (size_t)transfer->actual_length;
	/* Those bytes may have been the last of the payload.  It is over then,
	 * and what follows starts with a header: left open, the next payload's
	 * first transfer would be skipped as the tail of this one. */
	if (strmh->bulk_max_payload
			&& strmh->bulk_payload_bytes >= strmh->bulk_max_payload)
		strmh->bulk_payload_open = 0;
}

/* Bounds for the bulk transfer buffer when the device leaves
 * dwMaxPayloadTransferSize at 0 in its probe/commit answer and the payload
 * cannot be read in pieces. */
#define LIBUVC_BULK_FALLBACK_MIN_XFER (16u * 1024u)
#define LIBUVC_BULK_FALLBACK_MAX_XFER (1024u * 1024u)
#define LIBUVC_BULK_PAYLOAD_HEADER_ROOM 256u	/* bHeaderLength is one byte */

/* A payload larger than this many packets is read in pieces of this many:
 * 16 KiB at high speed, 32 KiB at SuperSpeed.  A piece must be a whole
 * number of packets, or a full one could not be told from the short packet
 * that ends a payload. */
#define LIBUVC_BULK_CHUNK_PACKETS 32u
#define LIBUVC_BULK_CHUNK_PACKETS_MIN 8u	/* fewer is not worth the reaps */
#define LIBUVC_BULK_CHUNK_PACKETS_MAX 1024u

/** @internal
 * @brief wMaxPacketSize of the bulk streaming endpoint, 0 if not found.
 */
static size_t _uvc_bulk_max_packet(const struct libusb_interface *interface,
		uint8_t endpoint_address) {
	const struct libusb_interface_descriptor *altsetting;
	int i;

	if (!interface || interface->num_altsetting < 1 || !interface->altsetting)
		return 0;
	altsetting = &interface->altsetting[0];
	for (i = 0; i < altsetting->bNumEndpoints; i++) {
		const struct libusb_endpoint_descriptor *endpoint = &altsetting->endpoint[i];

		if (endpoint->bEndpointAddress == endpoint_address)
			return endpoint->wMaxPacketSize & 0x07ffu;
	}
	return 0;
}

/** @internal
 * @brief Packets per transfer when reading a payload in pieces; 0 = don't.
 *
 * A/B: setprop debug.consolation.bulk_chunk 0 reads one payload per transfer
 * as before; any other number is the packet count to use.
 */
static unsigned int _uvc_bulk_chunk_packets(void) {
#ifdef __ANDROID__
	char value[PROP_VALUE_MAX] = {0};

	if (__system_property_get("debug.consolation.bulk_chunk", value) > 0 && value[0]) {
		const int forced = atoi(value);

		if (forced <= 0)
			return 0;
		return forced > (int)LIBUVC_BULK_CHUNK_PACKETS_MAX
			? LIBUVC_BULK_CHUNK_PACKETS_MAX : (unsigned int)forced;
	}
#endif
	return LIBUVC_BULK_CHUNK_PACKETS;
}

/** @internal
 * @brief Size of each bulk transfer buffer; also sets bulk_max_payload.
 *
 * When the payloads are larger than a chunk (or the device does not say how
 * large they are), transfers are one chunk and a payload spans several.
 * Otherwise a transfer is the negotiated dwMaxPayloadTransferSize and holds
 * exactly one payload.
 */
static size_t _uvc_bulk_transfer_size(uvc_stream_handle_t *strmh, size_t max_packet) {
	const size_t declared = strmh->cur_ctrl.dwMaxPayloadTransferSize;
	size_t packets = max_packet ? _uvc_bulk_chunk_packets() : 0;
	size_t size;

	if (packets && declared && !(declared % max_packet)) {
		/* A payload of exactly the declared maximum ends on a full packet,
		 * with nothing on the wire to mark it.  Its last piece must then end
		 * there too, or the transfer would stay open and run on into the
		 * next payload: the pieces have to divide the maximum evenly. */
		const size_t payload_packets = declared / max_packet;

		while (packets >= LIBUVC_BULK_CHUNK_PACKETS_MIN && payload_packets % packets)
			packets--;
		if (packets < LIBUVC_BULK_CHUNK_PACKETS_MIN)
			packets = 0;
	}

	if (packets && (!declared || declared > packets * max_packet)) {
		/* declared == 0: only a short packet ends a payload. */
		strmh->bulk_max_payload = declared;
		return packets * max_packet;
	}

	size = declared;
	if (UNLIKELY(!size)) {
		/* Some devices answer the probe with 0, which would give
		 * zero-length transfers and a stream that never delivers.  Size the
		 * buffer for a whole frame in one payload (bounded), since nothing
		 * smaller is known to be enough. */
		size = (size_t)strmh->cur_ctrl.dwMaxVideoFrameSize + LIBUVC_BULK_PAYLOAD_HEADER_ROOM;
		if (size < LIBUVC_BULK_FALLBACK_MIN_XFER)
			size = LIBUVC_BULK_FALLBACK_MIN_XFER;
		if (size > LIBUVC_BULK_FALLBACK_MAX_XFER)
			size = LIBUVC_BULK_FALLBACK_MAX_XFER;
		/* Both bounds are multiples of every bulk wMaxPacketSize (512, 1024);
		 * keep the result one too, so a full-size packet can never overflow. */
		size = (size + 1023u) & ~(size_t)1023u;
	}
	/* Every transfer is a payload of its own. */
	strmh->bulk_max_payload = size;
	return size;
}

uvc_error_t _uvc_stream_setup_bulk_transfers(uvc_stream_handle_t *strmh,
		const struct libusb_interface *interface,
		uvc_format_desc_t *format_desc) {
	struct libusb_transfer *transfer;
	int transfer_id;
	const size_t max_packet = _uvc_bulk_max_packet(interface,
		format_desc->parent->bEndpointAddress);
	const size_t transfer_size = _uvc_bulk_transfer_size(strmh, max_packet);

	MARK("bulk transfer mode");
	strmh->bulk_payload_open = 0;
#ifdef __ANDROID__
	/* Tag must match the one apps allowlist via log.tag.* (see stream_iso.c). */
	__android_log_print(strmh->cur_ctrl.dwMaxPayloadTransferSize
			? ANDROID_LOG_INFO : ANDROID_LOG_WARN, "libUVCCamera",
		"libuvc bulk: dwMaxPayloadTransferSize=%u wMaxPacketSize=%zu -> "
		"%d transfers of %zu bytes, %s",
		(unsigned)strmh->cur_ctrl.dwMaxPayloadTransferSize, max_packet,
		(int)LIBUVC_NUM_TRANSFER_BUFS, transfer_size,
		strmh->bulk_max_payload == transfer_size
			? "one payload each" : "payloads span transfers");
#endif
	strmh->diag_selected_altsetting = 0;
	strmh->num_transfer_bufs = LIBUVC_NUM_TRANSFER_BUFS;
	for (transfer_id = 0; transfer_id < (int)strmh->num_transfer_bufs; ++transfer_id) {
		transfer = libusb_alloc_transfer(0);
		strmh->transfers[transfer_id] = transfer;
		strmh->transfer_bufs[transfer_id] = malloc(transfer_size);
		if (UNLIKELY(!transfer || !strmh->transfer_bufs[transfer_id])) {
			_uvc_free_transfer(strmh, transfer_id);
			return UVC_ERROR_NO_MEM;
		}
		libusb_fill_bulk_transfer(transfer, strmh->devh->usb_devh,
			format_desc->parent->bEndpointAddress,
			strmh->transfer_bufs[transfer_id],
			(int)transfer_size, _uvc_stream_callback,
			(void *)strmh, LIBUVC_STREAM_XFER_TIMEOUT_MS);
		/* See stream_iso.c: build the URBs once, resubmit without allocating. */
		if (UNLIKELY(libusb_prealloc_bulk_urbs(transfer) != LIBUSB_SUCCESS))
			UVC_DEBUG("bulk transfer %d: URB prealloc failed, using slow path", transfer_id);
	}
	return UVC_SUCCESS;
}
