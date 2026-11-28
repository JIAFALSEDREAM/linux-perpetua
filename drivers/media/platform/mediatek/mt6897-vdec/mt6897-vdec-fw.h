/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * What the kernel and the video firmware of the MT6897 exchange for decoding.
 * Messages and structures follow vdec_ipi_msg.h and vcodec_ipi_msg.h of the
 * vendor kernel for this SoC; the sizes are checked below.
 */
#ifndef __MT6897_VDEC_FW_H
#define __MT6897_VDEC_FW_H

#include <linux/build_bug.h>
#include <linux/stddef.h>
#include <linux/types.h>
#include <linux/videodev2.h>

/* The two services of the decoder behind one mailbox slot */
#define VDEC_SRV_COMMON			1
#define VDEC_SRV_RESOURCE		2
#define VDEC_SHARE_BUF_SIZE		64

/* Kernel to firmware, and the answer of the firmware at +0x1000 */
#define AP_IPIMSG_DEC_INIT		0xa000
#define AP_IPIMSG_DEC_START		0xa001
#define AP_IPIMSG_DEC_DEINIT		0xa002
#define AP_IPIMSG_DEC_RESET		0xa003
#define AP_IPIMSG_DEC_SET_PARAM		0xa004
#define AP_IPIMSG_DEC_FRAME_BUFFER	0xa006
#define VCU_IPIMSG_DEC_INIT_DONE	0xb000
#define VCU_IPIMSG_DEC_DONE		0xb006

/* Firmware to kernel, and the answer of the kernel at +0x1000 */
#define VCU_IPIMSG_DEC_PUT_FRAME_BUFFER	0xc000
#define VCU_IPIMSG_DEC_LOCK_CORE	0xc001
#define VCU_IPIMSG_DEC_UNLOCK_LAT	0xc004
#define VCU_IPIMSG_DEC_MEM_ALLOC	0xc005
#define VCU_IPIMSG_DEC_MEM_FREE		0xc006
#define VCU_IPIMSG_DEC_WAITISR		0xc007
#define VCU_IPIMSG_DEC_CHECK_CODEC_ID	0xc009
#define AP_IPIMSG_DEC_CHECK_CODEC_ID_DONE 0xd008

/* Working memory the firmware asks for */
#define VDEC_MEM_SW			0	/* read by the firmware itself */
#define VDEC_MEM_HW			1	/* read by the decoder hardware */
#define VDEC_MEM_UBE_HW			2
#define VDEC_MEM_SHM			6	/* the shared memory of the session */

#define VDEC_RESET_FLUSH		0
#define VDEC_RESET_DRAIN		1

/* vdec_changed_info after a start */
#define VDEC_RES_CHANGE			BIT(0)
#define VDEC_HW_NOT_SUPPORT		BIT(2)
#define VDEC_NEED_SEQ_HEADER		BIT(3)
#define VDEC_NEED_MORE_OUTPUT_BUF	BIT(4)	/* the same buffer again, after a frame buffer */

#define VDEC_SET_PARAM_DEC_PARAMS	22
#define VDEC_SET_PARAM_MMDVFS		23
#define VDEC_MMDVFS_START		0
#define VDEC_MMDVFS_END			4
#define VDEC_PARAM_FRAME_SIZE		BIT(1)
#define VDEC_PARAM_OPERATING_RATE	BIT(7)

#define VDEC_MAX_FRAMES			64
#define VDEC_MAX_PLANES			8
#define VDEC_MAX_CAPS			128

struct vdec_share_obj {
	s32 id;
	u32 len;
	u8 share_buf[VDEC_SHARE_BUF_SIZE];
};

struct vdec_msg_prefix {
	u32 msg_id, ctx_id;
	s32 status;
	u32 reserved;
	u64 ap_inst_addr;
};

struct vdec_ap_cmd {
	u32 msg_id, ctx_id;
	u64 vcu_inst_addr;
	u32 drain_type, reserved;
};

struct vdec_ap_start {
	u32 msg_id, ctx_id;
	u64 vcu_inst_addr;
	u32 data[6];	/* bytes in the buffer, size of the buffer, flags */
};

struct vdec_ap_set_param {
	u32 msg_id, ctx_id;
	u64 vcu_inst_addr;
	u32 id, reserved;
	u32 data[10];
};

struct vdec_ack {
	struct vdec_msg_prefix p;
	s32 codec_id;
	u32 no_need_put;
	u64 payload;
};

struct vdec_init_ack {
	struct vdec_msg_prefix p;
	u64 vcu_inst_addr;
};

struct vdec_mem_obj {
	u32 type, len;
	u64 iova, pa, va;
};

struct vdec_mem_op {
	struct vdec_msg_prefix p;
	struct vdec_mem_obj mem;
	u32 vcp_addr[2];
};

struct vdec_ipi_fb {
	u64 vdec_fb_va, y_fb_dma, c_fb_dma, dma_general_addr;
	s32 general_size;
	u32 reserved;
};

struct vdec_fb_entry {
	u64 vdec_fb_va, timestamp;
	u16 field, frame_type;
	u32 reserved;
};

struct vdec_ring_bs {
	u64 vdec_bs_va_list[VDEC_MAX_FRAMES];
	u32 read_idx, write_idx, count, reserved;
};

struct vdec_ring_fb {
	struct vdec_fb_entry fb_list[VDEC_MAX_FRAMES];
	u32 read_idx, write_idx, count, reserved;
};

struct vdec_dec_params {
	u32 dec_param_change, decode_mode, frame_size_width, frame_size_height;
	u32 fixed_max_frame_size_width, fixed_max_frame_size_height;
	u32 fixed_max_frame_buffer_mode;
	u64 crc_path, golden_path;
	u32 wait_key_frame, nal_size_length, svp_mode, operating_rate;
	u32 decode_error_handle_mode, queued_frame_buf_count;
	s32 priority, slice_count;
	u32 vpeek;
};

struct vdec_dec_info {
	u32 dpb_sz, vdec_changed_info;
	u64 bs_dma, bs_fd, fb_dma[VDEC_MAX_PLANES], fb_fd[VDEC_MAX_PLANES];
	u64 vdec_bs_va, vdec_fb_va;
	u32 fb_num_planes, index, error_map;
	u64 timestamp;
	u32 queued_frame_buf_count;
};

struct vdec_pic_info {
	u32 pic_w, pic_h, buf_w, buf_h;
	u32 fb_sz[VDEC_MAX_PLANES];
	u32 bitdepth, layout_mode, fourcc, field;
};

/* The shared structure of a session */
struct vdec_vsi {
	struct vdec_ring_bs list_free_bs;
	struct vdec_ring_fb list_free;
	struct vdec_ring_fb list_disp;
	struct vdec_dec_params dec_params;
	struct vdec_dec_info dec;
	struct vdec_pic_info pic;
	u32 color_desc[18];
	struct v4l2_rect crop;
	struct v4l2_fract time_per_frame;
	u32 video_formats[VDEC_MAX_CAPS][4];
	u32 vdec_framesizes[VDEC_MAX_CAPS][10];
	u32 aspect_ratio, fix_buffers, fix_buffers_svp, interlacing, codec_type;
	u8 input_driven, output_async, low_pw_mode, in_group, cpu_hint;
	s8 crc_path[256], golden_path[256];
	u64 general_buf_dma;
	s32 general_buf_fd;
	u32 general_buf_size;
	u64 meta_buf_dma;
	s32 meta_buf_fd;
	u32 meta_buf_size;
	u32 ipi_blocked, interlacing_fieldseq;
	u8 hdr[176];	/* HDR data, trick mode: not used */
	/* What the firmware picks the clock of the decoder by */
	u32 ctx_id;
	s32 op_rate, op_rate_adaptive, priority;
	u32 codec_fmt;
	s32 target_freq;	/* its answer */
	u32 is_active;
	u64 vp_mode_src_buf[2];
};

static_assert(sizeof(struct vdec_share_obj) == 72);
static_assert(sizeof(struct vdec_ack) == 40);
static_assert(sizeof(struct vdec_mem_op) == VDEC_SHARE_BUF_SIZE);
static_assert(sizeof(struct vdec_ap_set_param) == VDEC_SHARE_BUF_SIZE);
static_assert(sizeof(struct vdec_ipi_fb) == 40);
static_assert(offsetof(struct vdec_vsi, dec_params) == 3632);
static_assert(offsetof(struct vdec_vsi, dec) == 3720);
static_assert(offsetof(struct vdec_vsi, pic) == 3920);
static_assert(offsetof(struct vdec_vsi, crop) == 4056);
static_assert(offsetof(struct vdec_vsi, aspect_ratio) == 11248);
static_assert(offsetof(struct vdec_vsi, input_driven) == 11268);
static_assert(offsetof(struct vdec_vsi, general_buf_dma) == 11792);
static_assert(offsetof(struct vdec_vsi, ipi_blocked) == 11824);
static_assert(offsetof(struct vdec_vsi, ctx_id) == 12008);
static_assert(offsetof(struct vdec_vsi, is_active) == 12032);
static_assert(sizeof(struct vdec_vsi) == 12056);

/*
 * The clock scaling part of the firmware (MMDVFS): one 8-byte message, the
 * answer is a bit in the shared memory. Offsets as in the vendor's
 * mtk-mmdvfs-v3-memory.h.
 */
#define MMDVFS_FUNC_INIT		0
#define MMDVFS_FUNC_CLKMUX_ENABLE	1
#define MMDVFS_MAX_OPP			8
#define MMDVFS_MUX_VDEC			0
#define MMDVFS_MEM_LOG_FLAG		0x0
#define MMDVFS_MEM_FREERUN		0x4
#define MMDVFS_MEM_SYNC_FUNC		0xc
#define MMDVFS_MEM_SYNC_DATA		0x10
#define MMDVFS_MEM_VMRC_LOG_FLAG	0x14
#define MMDVFS_MEM_CLKMUX_ENABLE	0x90

struct mmdvfs_ipi {
	u8 func, idx, opp, ack;
	u32 base;
};

#endif
