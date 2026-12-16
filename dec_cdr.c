/*
 *			GPAC - Multimedia Framework C SDK
 *
 *  This file is part of GPAC / CorelDRAW decoder filter, based on libcdr
 *  (https://github.com/LibreOffice/libcdr).
 *
 *  Takes a whole document and outputs one raw RGB frame: its first page, on
 *  white, at 150 dots per inch. cdr_decode.cpp reads the document and
 *  page_painter.cpp draws it.
 */

#include <gpac/filters.h>
#include <gpac/constants.h>
#include <string.h>
#include <stdlib.h>

#include "cdr_decode.h"

typedef struct
{
	GF_FilterPid *ipid, *opid;
} GF_CDRDecCtx;

static GF_Err cdrdec_configure_pid(GF_Filter *filter, GF_FilterPid *pid, Bool is_remove)
{
	GF_CDRDecCtx *ctx = (GF_CDRDecCtx *)gf_filter_get_udta(filter);

	if (is_remove)
	{
		if (ctx->opid)
		{
			gf_filter_pid_remove(ctx->opid);
			ctx->opid = NULL;
		}
		ctx->ipid = NULL;
		return GF_OK;
	}
	if (!gf_filter_pid_check_caps(pid))
		return GF_NOT_SUPPORTED;

	ctx->ipid = pid;
	gf_filter_pid_set_framing_mode(pid, GF_TRUE);

	if (!ctx->opid)
		ctx->opid = gf_filter_pid_new(filter);

	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_STREAM_TYPE, &PROP_UINT(GF_STREAM_VISUAL));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_CODECID, &PROP_UINT(GF_CODECID_RAW));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_PIXFMT, &PROP_UINT(GF_PIXEL_RGB));

	return GF_OK;
}

static GF_Err cdrdec_process(GF_Filter *filter)
{
	GF_FilterPacket *pck, *dst_pck;
	u8 *data, *output;
	u32 size, width, height;
	CDRPicture pic;
	CDRStatus status;
	GF_CDRDecCtx *ctx = (GF_CDRDecCtx *)gf_filter_get_udta(filter);

	pck = gf_filter_pid_get_packet(ctx->ipid);
	if (!pck)
	{
		if (gf_filter_pid_is_eos(ctx->ipid))
		{
			gf_filter_pid_set_eos(ctx->opid);
			return GF_EOS;
		}
		return GF_OK;
	}
	data = (u8 *)gf_filter_pck_get_data(pck, &size);
	if (!data)
	{
		gf_filter_pid_drop_packet(ctx->ipid);
		return GF_IO_ERR;
	}

	/* (the whole page is drawn here: a file is one picture) */
	status = cdr_decode(data, size, 0, &pic);
	gf_filter_pid_drop_packet(ctx->ipid);

	switch (status)
	{
	case CDR_OK:
		break;
	case CDR_NO_MEMORY:
		return GF_OUT_OF_MEM;
	case CDR_NOT_SUPPORTED:
		GF_LOG(GF_LOG_ERROR, GF_LOG_CODEC, ("[CDRDec] not a CorelDRAW document that libcdr reads\n"));
		return GF_NOT_SUPPORTED;
	default:
		GF_LOG(GF_LOG_ERROR, GF_LOG_CODEC, ("[CDRDec] damaged document: no page in it\n"));
		return GF_NON_COMPLIANT_BITSTREAM;
	}

	width = (u32)pic.width;
	height = (u32)pic.height;
	GF_LOG(GF_LOG_INFO, GF_LOG_CODEC, ("[CDRDec] page 1 of %d, %ux%u\n", pic.pages, width, height));

	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_WIDTH, &PROP_UINT(width));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_HEIGHT, &PROP_UINT(height));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_STRIDE, &PROP_UINT(width * 3));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_PIXFMT, &PROP_UINT(GF_PIXEL_RGB));

	dst_pck = gf_filter_pck_new_alloc(ctx->opid, width * height * 3, &output);
	if (!dst_pck)
	{
		free(pic.rgb);
		return GF_OUT_OF_MEM;
	}
	memcpy(output, pic.rgb, (size_t)width * height * 3);
	free(pic.rgb);

	gf_filter_pck_set_cts(dst_pck, 0);
	gf_filter_pck_set_sap(dst_pck, GF_FILTER_SAP_1);
	gf_filter_pck_send(dst_pck);

	gf_filter_pid_set_eos(ctx->opid);
	return GF_EOS;
}

static const char *cdrdec_probe_data(const u8 *data, u32 size, GF_FilterProbeScore *score)
{
	/* CorelDRAW 1 and 2, then 3 to X3; the later ones are ZIP archives, told by
	 * their extension or their type */
	if (size >= 12 && data[0] == 'W' && data[1] == 'L' && data[2] >= 'a' && data[2] <= 'z')
	{
		*score = GF_FPROBE_SUPPORTED;
		return "application/vnd.corel-draw";
	}
	if (size >= 12 && !memcmp(data, "RIFF", 4) && (!memcmp(data + 8, "CDR", 3) || !memcmp(data + 8, "cdr", 3)))
	{
		*score = GF_FPROBE_SUPPORTED;
		return "application/vnd.corel-draw";
	}
	if (size >= 12 && (!memcmp(data, "RIFF", 4) || !memcmp(data, "RIFX", 4)) && !memcmp(data + 8, "CMX1", 4))
	{
		*score = GF_FPROBE_SUPPORTED;
		return "image/x-cmx";
	}
	return NULL;
}

static const GF_FilterCapability CDRDecCaps[] =
	{
		CAP_UINT(GF_CAPS_INPUT, GF_PROP_PID_STREAM_TYPE, GF_STREAM_FILE),
		CAP_STRING(GF_CAPS_INPUT, GF_PROP_PID_FILE_EXT, "cdr|cdt|cmx"),
		CAP_STRING(GF_CAPS_INPUT, GF_PROP_PID_MIME, 
				   "application/vnd.corel-draw|application/x-coreldraw|application/coreldraw|application/cdr|application/x-cdr|"
				   "image/cdr|image/x-cdr|image/x-coreldraw|image/x-coreldrawtemplate|image/x-cmx|application/x-cmx|application/cmx"),
		CAP_UINT(GF_CAPS_OUTPUT, GF_PROP_PID_STREAM_TYPE, GF_STREAM_VISUAL),
		CAP_UINT(GF_CAPS_OUTPUT, GF_PROP_PID_CODECID, GF_CODECID_RAW),
};

GF_FilterRegister CDRDecoderRegister = {
	.name = "cdrdec",
	GF_FS_SET_DESCRIPTION("CorelDRAW decoder")
		GF_FS_SET_HELP("This filter draws the first page of CorelDRAW documents (CDR, CDT) and exchange files (CMX) using libcdr: shapes, texts with substitute fonts, pictures, pattern and fountain fills.")
			.private_size = sizeof(GF_CDRDecCtx),
	SETCAPS(CDRDecCaps),
	.configure_pid = cdrdec_configure_pid,
	.process = cdrdec_process,
	.probe_data = cdrdec_probe_data,
};

const GF_FilterRegister *EMSCRIPTEN_KEEPALIVE cdrdec_register(GF_FilterSession *session)
{
	return &CDRDecoderRegister;
}

#include "filter_register.h"
__attribute__((constructor))
void register_cdrdec(void) {
    gf_filter_auto_register("cdrdec", cdrdec_register);
}
