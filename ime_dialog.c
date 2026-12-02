/*
	VitaShell
	Copyright (C) 2015-2016, TheFloW

	This program is free software: you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation, either version 3 of the License, or
	(at your option) any later version.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#include "main.h"
#include "ime_dialog.h"

static int ime_dialog_running = 0;

static uint16_t ime_title_utf16[SCE_IME_DIALOG_MAX_TITLE_LENGTH + 1];
static uint16_t ime_initial_text_utf16[SCE_IME_DIALOG_MAX_TEXT_LENGTH + 1];
static uint16_t ime_input_text_utf16[SCE_IME_DIALOG_MAX_TEXT_LENGTH + 1];
static uint8_t ime_input_text_utf8[SCE_IME_DIALOG_MAX_TEXT_LENGTH * 4 + 1];

void utf16_to_utf8(const uint16_t *src, uint8_t *dst, size_t dst_size) {
	if (dst_size == 0)
		return;

	size_t out = 0;
	for (size_t i = 0; src[i]; i++) {
		if ((src[i] & 0xFF80) == 0) {
			if (out + 1 >= dst_size) break;
			dst[out++] = src[i] & 0xFF;
		} else if ((src[i] & 0xF800) == 0) {
			if (out + 2 >= dst_size) break;
			dst[out++] = ((src[i] >> 6) & 0xFF) | 0xC0;
			dst[out++] = (src[i] & 0x3F) | 0x80;
		} else if ((src[i] & 0xFC00) == 0xD800 && (src[i + 1] & 0xFC00) == 0xDC00) {
			if (out + 4 >= dst_size) break;
			dst[out++] = (((src[i] + 64) >> 8) & 0x3) | 0xF0;
			dst[out++] = (((src[i] >> 2) + 16) & 0x3F) | 0x80;
			dst[out++] = ((src[i] >> 4) & 0x30) | 0x80 | ((src[i + 1] << 2) & 0xF);
			dst[out++] = (src[i + 1] & 0x3F) | 0x80;
			i += 1;
		} else {
			if (out + 3 >= dst_size) break;
			dst[out++] = ((src[i] >> 12) & 0xF) | 0xE0;
			dst[out++] = ((src[i] >> 6) & 0x3F) | 0x80;
			dst[out++] = (src[i] & 0x3F) | 0x80;
		}
	}

	dst[out] = '\0';
}

void utf8_to_utf16(const uint8_t *src, uint16_t *dst, size_t dst_len) {
	if (dst_len == 0)
		return;

	size_t out = 0;
	for (size_t i = 0; src[i] && out + 1 < dst_len;) {
		if ((src[i] & 0xF8) == 0xF0 && src[i + 1] && src[i + 2] && src[i + 3]) {
			uint32_t cp = ((uint32_t)(src[i] & 0x07) << 18) |
			              ((uint32_t)(src[i + 1] & 0x3F) << 12) |
			              ((uint32_t)(src[i + 2] & 0x3F) << 6) |
			              (uint32_t)(src[i + 3] & 0x3F);
			if (cp >= 0x10000 && cp <= 0x10FFFF && out + 2 < dst_len) {
				cp -= 0x10000;
				dst[out++] = (uint16_t)(0xD800 | (cp >> 10));
				dst[out++] = (uint16_t)(0xDC00 | (cp & 0x3FF));
			}
			i += 4;
		} else if ((src[i] & 0xF0) == 0xE0 && src[i + 1] && src[i + 2]) {
			dst[out++] = ((src[i] & 0x0F) << 12) | ((src[i + 1] & 0x3F) << 6) | (src[i + 2] & 0x3F);
			i += 3;
		} else if ((src[i] & 0xE0) == 0xC0 && src[i + 1]) {
			dst[out++] = ((src[i] & 0x1F) << 6) | (src[i + 1] & 0x3F);
			i += 2;
		} else {
			dst[out++] = src[i];
			i += 1;
		}
	}

	dst[out] = '\0';
}

int initImeDialog(char *title, char *initial_text, int max_text_length) {
	if (ime_dialog_running)
		return -1;

	if (max_text_length > SCE_IME_DIALOG_MAX_TEXT_LENGTH)
		max_text_length = SCE_IME_DIALOG_MAX_TEXT_LENGTH;

	// Convert UTF8 to UTF16
	utf8_to_utf16((const uint8_t *)title, ime_title_utf16, SCE_IME_DIALOG_MAX_TITLE_LENGTH + 1);
	utf8_to_utf16((const uint8_t *)initial_text, ime_initial_text_utf16, SCE_IME_DIALOG_MAX_TEXT_LENGTH + 1);

	SceImeDialogParam param;
	sceImeDialogParamInit(&param);

	param.supportedLanguages = 0x0001FFFF;
	param.languagesForced = SCE_TRUE;
	param.type = SCE_IME_TYPE_BASIC_LATIN;
	param.title = ime_title_utf16;
	param.maxTextLength = max_text_length;
	param.initialText = ime_initial_text_utf16;
	param.inputTextBuffer = ime_input_text_utf16;

	int res = sceImeDialogInit(&param);
	if (res >= 0)
		ime_dialog_running = 1;

	return res;
}

int isImeDialogRunning() {
	return ime_dialog_running;	
}

uint16_t *getImeDialogInputTextUTF16() {
	return ime_input_text_utf16;
}

uint8_t *getImeDialogInputTextUTF8() {
	return ime_input_text_utf8;
}

int updateImeDialog() {
	if (!ime_dialog_running)
		return IME_DIALOG_RESULT_NONE;

	SceCommonDialogStatus status = sceImeDialogGetStatus();
	if (status == IME_DIALOG_RESULT_FINISHED) {
		SceImeDialogResult result;
		memset(&result, 0, sizeof(SceImeDialogResult));
		sceImeDialogGetResult(&result);

		if (result.button == SCE_IME_DIALOG_BUTTON_CLOSE) {
			status = IME_DIALOG_RESULT_CANCELED;
		} else {
			// Convert UTF16 to UTF8
			utf16_to_utf8(ime_input_text_utf16, ime_input_text_utf8, sizeof(ime_input_text_utf8));
		}

		sceImeDialogTerm();

		ime_dialog_running = 0;
	}

	return status;
}