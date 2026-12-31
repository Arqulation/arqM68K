/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "cdi/mpegvideo.h"

#include <string.h>

// The clauses named are ITU-T H.262's (07/95). Its annex D.9 lists where ISO/IEC 11172-2 differs, and
// each of those is made as D.9 says: the mismatch control on every coefficient (D.9.1), macroblock
// stuffing (D.9.2), the escape's 14 or 22 bits (D.9.3), slices over more than a row (D.9.5), whole-pel
// vectors (D.9.7), and the f codes in the picture header (D.9.9). Not made: D-pictures (D.9.6).

struct MpegCode { uint16_t code; uint8_t length; int16_t value; };
#include "cdi/mpegtables.inc"

#define COUNT(table) ((int) (sizeof(table) / sizeof(table[0])))

// The bits of macroblock_type as mpegtables.inc has them
enum { TYPE_QUANT = 1, TYPE_FORWARD = 2, TYPE_BACKWARD = 4, TYPE_PATTERN = 8, TYPE_INTRA = 16 };
enum { PICTURE_I = 1, PICTURE_P = 2, PICTURE_B = 3 };
enum { STREAM_SIZE = 0x60000, CHROMA_WIDTH = CDI_MPEG_WIDTH / 2, CHROMA_HEIGHT = CDI_MPEG_HEIGHT / 2 };
enum { CODE_PICTURE = 0x00, CODE_SLICE_FIRST = 0x01, CODE_SLICE_LAST = 0xaf, CODE_SEQUENCE = 0xb3, CODE_END = 0xb7, CODE_GROUP = 0xb8 };

struct Frame {
	uint32_t timeCode;   // its group's time code
	uint16_t temporal;   // its temporal reference
	uint8_t y[CDI_MPEG_WIDTH * CDI_MPEG_HEIGHT];
	uint8_t cb[CHROMA_WIDTH * CHROMA_HEIGHT], cr[CHROMA_WIDTH * CHROMA_HEIGHT];
};

static struct {
	// The stream not yet decoded
	uint8_t stream[STREAM_SIZE];
	uint32_t from, to;
	// The sequence header (6.2.2.1)
	uint16_t width, height, rate;
	uint8_t intraMatrix[64], nonIntraMatrix[64];   // in the order of the block, not of the scan
	// Three pictures: the one being decoded and the two it is predicted from. past and future are the
	// reference pictures in display order; shown is the one to show, -1 for none
	struct Frame frames[3];
	int8_t past, future, shown;
	bool haveSequence;
	uint8_t events;
	uint32_t timeCode;   // the group's under way: hours, minutes, seconds and pictures, a byte each
} video;

// The picture and the slice under way: not kept between pictures
static struct {
	const uint8_t* data;
	uint32_t at, end;       // in bits
	int type, fullPel[2], fCode[2];
	int quantizer, dcPast[3], vector[2][2];
	struct Frame* into;
} now;

// 7.3: the scan (Figure 7-2) and the default intra matrix (6.3.11)
static const uint8_t scan[64] = {
	0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
	35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};
static const uint8_t defaultIntra[64] = {
	8, 16, 19, 22, 26, 27, 29, 34, 16, 16, 22, 24, 27, 29, 34, 37, 19, 22, 26, 27, 29, 34, 34, 38, 22, 22, 26, 27, 29, 34, 37, 40,
	22, 26, 27, 29, 32, 35, 40, 48, 26, 27, 29, 32, 35, 40, 48, 58, 26, 27, 29, 34, 38, 46, 56, 69, 27, 29, 35, 38, 46, 56, 69, 83,
};
// Picture rates times 1000 (Table 6-4)
static const int rates[16] = { 0, 23976, 24000, 25000, 29970, 30000, 50000, 59940, 60000 };

// For each 16 bits that can come next, the coefficient code they begin with (its place in mpegCoefficient
// and one more), made once
static uint8_t coefficientOf[65536];
static bool tablesMade;

void cdiMpegVideoPower(void) {
	memset(&video, 0, sizeof(video));
	video.past = video.future = video.shown = -1;
	if (!tablesMade) {
		for (int n = 0; n < COUNT(mpegCoefficient); n++) {
			uint32_t const first = (uint32_t) mpegCoefficient[n].code << (16 - mpegCoefficient[n].length);
			for (uint32_t rest = 0; rest < 1u << (16 - mpegCoefficient[n].length); rest++) coefficientOf[first | rest] = (uint8_t) (n + 1);
		}
		tablesMade = true;
	}
}

void cdiMpegVideoFlush(void) {
	video.from = video.to = 0;
	video.events = 0;
	// The picture shown is kept as the one a first P picture could be predicted from
	video.past = -1;
	video.future = video.shown;
}

void cdiMpegVideoData(const uint8_t* bytes, size_t count) {
	if (video.from) {
		memmove(video.stream, video.stream + video.from, video.to - video.from);
		video.to -= video.from;
		video.from = 0;
	}
	// More than there is room for: the decoder's buffer overflows, and the oldest is lost
	if (count > STREAM_SIZE) {
		bytes += count - STREAM_SIZE;
		count = STREAM_SIZE;
	}
	if (count > STREAM_SIZE - video.to) {
		uint32_t const lost = (uint32_t) count - (STREAM_SIZE - video.to);
		memmove(video.stream, video.stream + lost, video.to - lost);
		video.to -= lost;
	}
	memcpy(video.stream + video.to, bytes, count);
	video.to += (uint32_t) count;
}

size_t cdiMpegVideoWaiting(void) {
	return video.to - video.from;
}

int cdiMpegVideoRate(void) {
	return video.haveSequence ? rates[video.rate & 15] : 0;
}

// Bits of the picture under way, most significant first; past its end they are zeros
static uint32_t peek(int count) {
	uint64_t window = 0;
	uint32_t const byte = now.at >> 3;
	for (uint32_t n = 0; n < 5; n++) window = window << 8 | (byte + n < (now.end >> 3) ? now.data[byte + n] : 0);
	return (uint32_t) (window >> (40 - (now.at & 7) - (uint32_t) count)) & ((1u << count) - 1);
}

static uint32_t bits(int count) {
	uint32_t const value = peek(count);
	now.at += (uint32_t) count;
	return value;
}

// A code of one of the tables, or NO_CODE when the bits are none of them
enum { NO_CODE = -1000 };
static int coded(const struct MpegCode* table, int count) {
	uint32_t const next = peek(16);
	for (int n = 0; n < count; n++) {
		if (next >> (16 - table[n].length) == table[n].code) {
			now.at += table[n].length;
			return table[n].value;
		}
	}
	return NO_CODE;
}

static uint8_t clip(int value) {
	return (uint8_t) (value < 0 ? 0 : value > 255 ? 255 : value);
}

// The inverse transform (annex A): each output the sum of its row's or column's coefficients times
// cos((2x + 1)u * pi / 16), in whole numbers. cosines has cos(k * pi / 16) times 2 to the 14th.
static const int16_t cosines[32] = {
	16384, 16069, 15137, 13623, 11585, 9102, 6270, 3196, 0, -3196, -6270, -9102, -11585, -13623, -15137, -16069,
	-16384, -16069, -15137, -13623, -11585, -9102, -6270, -3196, 0, 3196, 6270, 9102, 11585, 13623, 15137, 16069,
};

static void transform(int* block) {
	int64_t half[64];
	for (int row = 0; row < 8; row++) {
		for (int x = 0; x < 8; x++) {
			// The first coefficient counts 1 / sqrt(2), which is cos(4 * pi / 16)
			int64_t sum = (int64_t) block[row * 8] * cosines[4];
			for (int u = 1; u < 8; u++) sum += (int64_t) block[row * 8 + u] * cosines[(2 * x + 1) * u & 31];
			half[row * 8 + x] = sum;
		}
	}
	for (int column = 0; column < 8; column++) {
		for (int y = 0; y < 8; y++) {
			int64_t sum = half[column] * cosines[4];
			for (int v = 1; v < 8; v++) sum += half[v * 8 + column] * cosines[(2 * y + 1) * v & 31];
			// Two factors of a half, and the two tables' 2 to the 14th each
			sum += (int64_t) 1 << 29;
			block[y * 8 + column] = (int) (sum >> 30);
		}
	}
}

// A block's coefficients (7.2), put back to their sizes (7.4, with D.9.1 for the mismatch) and transformed
static bool blockCoefficients(int* block, int plane, bool intra) {
	memset(block, 0, 64 * sizeof(int));
	int n = 0;
	if (intra) {
		// The first coefficient: how many bits its difference has, then the difference (7.2.1)
		int const size = plane ? coded(mpegSizeChrominance, COUNT(mpegSizeChrominance)) : coded(mpegSizeLuminance, COUNT(mpegSizeLuminance));
		if (size < 0) return false;
		int difference = 0;
		if (size) {
			difference = (int) bits(size);
			if (!(difference >> (size - 1))) difference -= (1 << size) - 1;
		}
		now.dcPast[plane] += difference * 8;
		block[0] = now.dcPast[plane];
		n = 1;
	}
	const uint8_t* const matrix = intra ? video.intraMatrix : video.nonIntraMatrix;
	for (bool first = !intra;; first = false) {
		int run, level;
		uint32_t const next = peek(16);
		if (first && next >> 15) {
			// A non-intra block's first coefficient: 1 s is run 0, level 1 (Table B.14's note 3)
			now.at++;
			run = 0;
			level = 1;
			if (bits(1)) level = -level;
		} else if (!first && next >> 14 == 2) {
			now.at += 2;   // the end of the block
			break;
		} else if (next >> 10 == 1) {
			// The escape (D.9.3): a run of 6 bits, and a level of 8, or of 16 when the 8 say so
			now.at += 6;
			run = (int) bits(6);
			level = (int) bits(8);
			if (level == 0) level = (int) bits(8);
			else if (level == 128) level = (int) bits(8) - 256;
			else if (level > 128) level -= 256;
		} else {
			int const which = coefficientOf[next];
			if (!which) return false;
			now.at += mpegCoefficient[which - 1].length;
			run = mpegCoefficient[which - 1].value >> 8;
			level = mpegCoefficient[which - 1].value & 255;
			if (bits(1)) level = -level;
		}
		n += run;
		if (n > 63) return false;
		int const at = scan[n++];
		int value;
		if (intra) value = 2 * level * now.quantizer * matrix[at] / 16;
		else value = (2 * level + (level > 0 ? 1 : -1)) * now.quantizer * matrix[at] / 16;
		// Every coefficient that comes out even is made odd, toward zero
		if (!(value & 1)) value -= value > 0 ? 1 : value < 0 ? -1 : 0;
		block[at] = value > 2047 ? 2047 : value < -2048 ? -2048 : value;
	}
	transform(block);
	return true;
}

// A motion vector's part (7.6.3.1), on from the one before it
static bool vectorPart(int direction, int part) {
	int const code = coded(mpegMotion, COUNT(mpegMotion));
	if (code == NO_CODE) return false;
	int const signedCode = code, size = now.fCode[direction] - 1, f = 1 << size;
	int delta = signedCode;
	if (f != 1 && signedCode) {
		int const residual = (int) bits(size);
		delta = ((signedCode < 0 ? -signedCode : signedCode) - 1) * f + residual + 1;
		if (signedCode < 0) delta = -delta;
	}
	int value = now.vector[direction][part] + delta;
	if (value < -16 * f) value += 32 * f;
	if (value > 16 * f - 1) value -= 32 * f;
	now.vector[direction][part] = value;
	return true;
}

// A block of a reference picture, moved by a vector in half pels (7.6.4), into or averaged with what a
// prediction already has. Places outside the picture are its edge's.
static void predict(const uint8_t* from, int stride, int width, int height, int x, int y, int size, int vx, int vy, int* to, bool average) {
	int const wholeX = vx >> 1, wholeY = vy >> 1, halfX = vx & 1, halfY = vy & 1;
	for (int row = 0; row < size; row++) {
		for (int column = 0; column < size; column++) {
			int x0 = x + column + wholeX, y0 = y + row + wholeY, x1 = x0 + halfX, y1 = y0 + halfY;
			x0 = x0 < 0 ? 0 : x0 >= width ? width - 1 : x0;
			x1 = x1 < 0 ? 0 : x1 >= width ? width - 1 : x1;
			y0 = y0 < 0 ? 0 : y0 >= height ? height - 1 : y0;
			y1 = y1 < 0 ? 0 : y1 >= height ? height - 1 : y1;
			int const sum = from[y0 * stride + x0] + from[y0 * stride + x1] + from[y1 * stride + x0] + from[y1 * stride + x1];
			int const value = (sum + 2) >> 2;
			int* const out = &to[row * size + column];
			*out = average ? (*out + value + 1) >> 1 : value;
		}
	}
}

// The prediction of a macroblock from one reference picture: its luminance, 16 by 16, then the two color
// differences, 8 by 8, with the vector halved toward zero (7.6.3.7)
static void predictFrom(const struct Frame* from, int mbx, int mby, int direction, int prediction[3][256], bool average) {
	int vx = now.vector[direction][0], vy = now.vector[direction][1];
	if (now.fullPel[direction]) vx *= 2, vy *= 2;
	int const width = (video.width + 15) & ~15, height = (video.height + 15) & ~15;
	predict(from->y, CDI_MPEG_WIDTH, width, height, mbx * 16, mby * 16, 16, vx, vy, prediction[0], average);
	predict(from->cb, CHROMA_WIDTH, width / 2, height / 2, mbx * 8, mby * 8, 8, vx / 2, vy / 2, prediction[1], average);
	predict(from->cr, CHROMA_WIDTH, width / 2, height / 2, mbx * 8, mby * 8, 8, vx / 2, vy / 2, prediction[2], average);
}

// A macroblock put into the picture: its prediction (none for an intra one) and what its blocks add
static void put(int mbx, int mby, int prediction[3][256], int blocks[6][64], int pattern, bool intra) {
	for (int b = 0; b < 6; b++) {
		int const plane = b < 4 ? 0 : b - 3, size = plane ? 8 : 16;
		int const ox = b < 4 ? (b & 1) * 8 : 0, oy = b < 4 ? (b >> 1) * 8 : 0;
		uint8_t* const to = plane == 0 ? now.into->y + (mby * 16 + oy) * CDI_MPEG_WIDTH + mbx * 16 + ox
			: (plane == 1 ? now.into->cb : now.into->cr) + mby * 8 * CHROMA_WIDTH + mbx * 8;
		int const stride = plane ? CHROMA_WIDTH : CDI_MPEG_WIDTH;
		bool const has = pattern >> (5 - b) & 1;
		for (int y = 0; y < 8; y++) {
			for (int x = 0; x < 8; x++) {
				int const before = intra ? 0 : prediction[plane][(oy + y) * size + ox + x];
				to[y * stride + x] = clip(before + (has ? blocks[b][y * 8 + x] : 0));
			}
		}
	}
}

// A macroblock no code stands for (7.6.6): in a P picture the one at its place before, and in a B picture
// one predicted as the macroblock before it was
static void skipped(int mbx, int mby, int lastType) {
	static int prediction[3][256], none[6][64];
	if (now.type == PICTURE_P) {
		now.vector[0][0] = now.vector[0][1] = 0;
		predictFrom(&video.frames[video.future], mbx, mby, 0, prediction, false);
	} else {
		if (lastType & TYPE_FORWARD) predictFrom(&video.frames[video.past], mbx, mby, 0, prediction, false);
		if (lastType & TYPE_BACKWARD) predictFrom(&video.frames[video.future], mbx, mby, 1, prediction, lastType & TYPE_FORWARD);
	}
	put(mbx, mby, prediction, none, 0, false);
}

// A slice (6.2.4): its macroblocks up to the next start code. In ISO/IEC 11172-2 it may go on over
// several rows (D.9.5).
static void slice(int row) {
	int const mbWidth = (video.width + 15) / 16, mbHeight = (video.height + 15) / 16;
	now.quantizer = (int) bits(5);
	while (bits(1)) bits(8);
	now.dcPast[0] = now.dcPast[1] = now.dcPast[2] = 1024;
	memset(now.vector, 0, sizeof(now.vector));
	int address = (row - 1) * mbWidth - 1, lastType = 0;
	bool first = true;
	static int blocks[6][64], prediction[3][256];
	while (now.at < now.end && peek(23)) {
		// The address: stuffing is passed over (D.9.2), and an escape is 33 more
		int increment = 0;
		for (;;) {
			if (peek(11) == 15) now.at += 11;
			else if (peek(11) == 8) now.at += 11, increment += 33;
			else break;
		}
		int const code = coded(mpegIncrement, COUNT(mpegIncrement));
		if (code < 0) return;
		increment += code;
		// The macroblocks between are skipped ones, but for those before a slice's first
		if (!first) {
			for (int n = 1; n < increment; n++) {
				int const at = address + n;
				if (at >= mbWidth * mbHeight) return;
				skipped(at % mbWidth, at / mbWidth, lastType);
			}
			if (increment > 1) {
				now.dcPast[0] = now.dcPast[1] = now.dcPast[2] = 1024;
				if (now.type == PICTURE_P) memset(now.vector, 0, sizeof(now.vector));
			}
		}
		first = false;
		address += increment;
		if (address < 0 || address >= mbWidth * mbHeight) return;
		int const mbx = address % mbWidth, mby = address / mbWidth;
		int const type = now.type == PICTURE_I ? coded(mpegTypeI, COUNT(mpegTypeI)) : now.type == PICTURE_P ? coded(mpegTypeP, COUNT(mpegTypeP)) : coded(mpegTypeB, COUNT(mpegTypeB));
		if (type < 0) return;
		if (type & TYPE_QUANT) now.quantizer = (int) bits(5);
		bool const intra = type & TYPE_INTRA;
		if (type & TYPE_FORWARD && (!vectorPart(0, 0) || !vectorPart(0, 1))) return;
		if (type & TYPE_BACKWARD && (!vectorPart(1, 0) || !vectorPart(1, 1))) return;
		if (intra) {
			memset(now.vector, 0, sizeof(now.vector));
		} else {
			now.dcPast[0] = now.dcPast[1] = now.dcPast[2] = 1024;
			// A P picture's macroblock with no vector has the zero one (7.6.3.5)
			if (now.type == PICTURE_P && !(type & TYPE_FORWARD)) memset(now.vector, 0, sizeof(now.vector));
			if (now.type == PICTURE_P) {
				predictFrom(&video.frames[video.future], mbx, mby, 0, prediction, false);
			} else {
				if (type & TYPE_FORWARD) predictFrom(&video.frames[video.past], mbx, mby, 0, prediction, false);
				if (type & TYPE_BACKWARD) predictFrom(&video.frames[video.future], mbx, mby, 1, prediction, type & TYPE_FORWARD);
			}
		}
		int pattern = intra ? 63 : 0;
		if (type & TYPE_PATTERN) {
			pattern = coded(mpegPattern, COUNT(mpegPattern));
			if (pattern < 0) return;
		}
		for (int b = 0; b < 6; b++) {
			if (pattern >> (5 - b) & 1 && !blockCoefficients(blocks[b], b < 4 ? 0 : b - 3, intra)) return;
		}
		put(mbx, mby, prediction, blocks, pattern, intra);
		lastType = type;
	}
}

// Where the next start code is, from a place in the stream: the place of its fourth byte, or 0
static uint32_t startCode(uint32_t from) {
	for (uint32_t at = from; at + 3 < video.to; at++) {
		if (!video.stream[at] && !video.stream[at + 1] && video.stream[at + 2] == 1) return at + 3;
	}
	return 0;
}

static void sequenceHeader(uint32_t at) {
	now.data = video.stream;
	now.at = at * 8;
	now.end = video.to * 8;
	uint16_t const width = (uint16_t) bits(12), height = (uint16_t) bits(12);
	bits(4);
	uint16_t const rate = (uint16_t) bits(4);
	bits(18 + 1 + 10 + 1);
	if (width != video.width || height != video.height || rate != video.rate) video.events |= CDI_MPEG_NEW_SIZE;
	video.width = width > CDI_MPEG_WIDTH ? CDI_MPEG_WIDTH : width;
	video.height = height > CDI_MPEG_HEIGHT ? CDI_MPEG_HEIGHT : height;
	video.rate = rate;
	// The matrices come in the scan's order (6.3.11)
	if (bits(1)) for (int n = 0; n < 64; n++) video.intraMatrix[scan[n]] = (uint8_t) bits(8);
	else memcpy(video.intraMatrix, defaultIntra, 64);
	if (bits(1)) for (int n = 0; n < 64; n++) video.nonIntraMatrix[scan[n]] = (uint8_t) bits(8);
	else memset(video.nonIntraMatrix, 16, 64);
	video.haveSequence = true;
}

int cdiMpegVideoPicture(void) {
	// What comes before the next picture: sequence headers, groups, the end
	for (;;) {
		uint32_t const code = startCode(video.from);
		if (!code) {
			// Nothing but what could be a start code's beginning is worth keeping
			if (video.to - video.from > 3) video.from = video.to - 3;
			return 0;
		}
		uint8_t const kind = video.stream[code];
		if (kind == CODE_PICTURE) {
			video.from = code - 3;
			break;
		}
		// A header is taken when all of it has come: when the start code after it has
		uint32_t const after = startCode(code + 1);
		if (!after && kind != CODE_END) {
			video.from = code - 3;
			return 0;
		}
		if (kind == CODE_SEQUENCE) {
			sequenceHeader(code + 1);
			video.events |= CDI_MPEG_SEQUENCE;
		} else if (kind == CODE_GROUP) {
			video.events |= CDI_MPEG_GROUP;
			// Its time code (6.2.2.6): a flag, the hours, the minutes, a one, the seconds, the pictures
			now.data = video.stream;
			now.at = (code + 1) * 8 + 1;
			now.end = after * 8;
			video.timeCode = bits(5) << 24;
			video.timeCode |= bits(6) << 16;
			bits(1);
			video.timeCode |= bits(6) << 8;
			video.timeCode |= bits(6);
		} else if (kind == CODE_END) {
			// The last reference picture is still to be shown
			video.from = code + 1;
			if (video.future >= 0) video.shown = video.future;
			int const events = video.events | CDI_MPEG_END;
			video.events = 0;
			return events;
		}
		video.from = after ? after - 3 : code + 1;
	}
	// The picture is all there when a start code that isn't a slice's follows its slices
	uint32_t const picture = video.from + 3;
	uint32_t end = 0;
	for (uint32_t code = startCode(picture + 1); code; code = startCode(code + 1)) {
		uint8_t const kind = video.stream[code];
		if (kind < CODE_SLICE_FIRST || kind > CODE_SLICE_LAST) {
			end = code - 3;
			break;
		}
	}
	if (!end) return 0;
	if (!video.haveSequence) {
		video.from = end;
		return 0;
	}
	now.data = video.stream;
	now.at = (picture + 1) * 8;
	now.end = end * 8;
	uint16_t const temporal = (uint16_t) bits(10);
	now.type = (int) bits(3);
	bits(16);
	if (now.type == PICTURE_P || now.type == PICTURE_B) {
		now.fullPel[0] = (int) bits(1);
		now.fCode[0] = (int) bits(3);
	}
	if (now.type == PICTURE_B) {
		now.fullPel[1] = (int) bits(1);
		now.fCode[1] = (int) bits(3);
	}
	bool const decodable = (now.type == PICTURE_I || (now.type == PICTURE_P && video.future >= 0 && now.fCode[0])
		|| (now.type == PICTURE_B && video.past >= 0 && video.future >= 0 && now.fCode[0] && now.fCode[1]));
	video.from = end;
	if (!decodable) return 0;
	// Into the picture that is neither reference (for a B picture), or the older one of them
	int into = 0;
	if (now.type == PICTURE_B) {
		while (into == video.past || into == video.future) into++;
	} else {
		while (into == video.future || (into == video.shown && video.shown != video.past)) into++;
		if (into > 2) into = video.past >= 0 ? video.past : 0;
	}
	now.into = &video.frames[into];
	now.into->temporal = temporal;
	now.into->timeCode = video.timeCode;
	for (uint32_t code = startCode(picture + 1); code && code - 3 < end; code = startCode(code + 1)) {
		uint8_t const kind = video.stream[code];
		if (kind < CODE_SLICE_FIRST || kind > CODE_SLICE_LAST) continue;
		uint32_t const next = startCode(code + 1);
		now.at = (code + 1) * 8;
		now.end = (next && next - 3 <= end ? next - 3 : end) * 8;
		slice(kind);
	}
	// In display order a reference picture comes after the B pictures that follow it in the stream
	if (now.type == PICTURE_B) {
		video.shown = (int8_t) into;
	} else {
		if (video.future >= 0) video.shown = video.future;
		video.past = video.future;
		video.future = (int8_t) into;
		if (video.shown < 0) video.shown = (int8_t) into;
	}
	int const events = video.events | CDI_MPEG_PICTURE;
	video.events = 0;
	return events;
}

bool cdiMpegVideoShown(const uint8_t** y, const uint8_t** cb, const uint8_t** cr, int* width, int* height) {
	if (video.shown < 0) return false;
	*y = video.frames[video.shown].y;
	*cb = video.frames[video.shown].cb;
	*cr = video.frames[video.shown].cr;
	*width = video.width;
	*height = video.height;
	return true;
}

void cdiMpegVideoShownTimes(uint32_t* timeCode, int* temporal) {
	*timeCode = video.shown < 0 ? 0 : video.frames[video.shown].timeCode;
	*temporal = video.shown < 0 ? 0 : video.frames[video.shown].temporal;
}

size_t cdiMpegVideoStateSize(void) { return sizeof(video); }
void cdiMpegVideoStateSave(uint8_t* out) { memcpy(out, &video, sizeof(video)); }

// Put back, with every place and size held to what there is
void cdiMpegVideoStateLoad(const uint8_t* in) {
	memcpy(&video, in, sizeof(video));
	if (video.to > STREAM_SIZE) video.to = STREAM_SIZE;
	if (video.from > video.to) video.from = video.to;
	if (video.width > CDI_MPEG_WIDTH) video.width = CDI_MPEG_WIDTH;
	if (video.height > CDI_MPEG_HEIGHT) video.height = CDI_MPEG_HEIGHT;
	if (video.past < -1 || video.past > 2) video.past = -1;
	if (video.future < -1 || video.future > 2) video.future = -1;
	if (video.shown < -1 || video.shown > 2) video.shown = -1;
	video.haveSequence = *(const uint8_t*) &video.haveSequence != 0 && video.width && video.height;
}
