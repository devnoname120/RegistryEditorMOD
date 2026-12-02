#include <limits>
#include <stdint.h>

#include <psp2/kernel/clib.h>
#include <psp2/kernel/modulemgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/registrymgr.h>
#include <psp2/sysmodule.h>
#include <paf.h>

#include "regs.h"

using namespace paf;

char    sceUserMainThreadName[]          = "RegistryEditor";
int     sceUserMainThreadPriority        = 0x10000100;
int     sceUserMainThreadCpuAffinityMask = 0x70000;
SceSize sceUserMainThreadStackSize       = 0x10000;

void operator delete(void *ptr, unsigned int)
{
	sce_paf_free(ptr);
}

namespace {

static const char kHexDigits[] = "0123456789ABCDEF";
static const int kMaxValueBytes = 2048;

struct RegistryDirectory
{
	char *name;
	RegistryDirectory *parent;
	int numSubDirs;
	int numKeys;
	RegistryDirectory **subdirs;
	RegistryKey **keys;
};

static int startsWith(const char *prefix, const char *str)
{
	return sce_paf_strncmp(prefix, str, sce_paf_strlen(prefix)) == 0;
}

static void initializeRegistryDirectory(RegistryDirectory *root)
{
	if (!regData || regDataSize <= 0)
		return;

	RegistryDirectory *curDir = root;
	int i = 0;

	while (i < regDataSize)
	{
		if (startsWith(curDir->name, regData[i].keyPath) &&
		    sce_paf_strcmp(curDir->name, regData[i].keyPath) != 0)
		{
			RegistryDirectory *childDir = (RegistryDirectory *)sce_paf_malloc(sizeof(RegistryDirectory));
			if (!childDir)
				return;

			childDir->numKeys = 0;
			childDir->numSubDirs = 0;
			childDir->parent = curDir;
			childDir->keys = NULL;
			childDir->subdirs = NULL;

			size_t curLen = sce_paf_strlen(curDir->name);
			const char *slash = sce_paf_strchr(regData[i].keyPath + curLen, '/');
			if (!slash)
			{
				sce_paf_free(childDir);
				return;
			}
			size_t len = (size_t)(slash - regData[i].keyPath) + 1;
			childDir->name = (char *)sce_paf_malloc(len + 1);
			if (!childDir->name)
			{
				sce_paf_free(childDir);
				return;
			}
			sce_paf_memcpy(childDir->name, regData[i].keyPath, len);
			childDir->name[len] = '\0';

			RegistryDirectory **newSubdirs = (RegistryDirectory **)sce_paf_realloc(
				curDir->subdirs, sizeof(RegistryDirectory *) * (size_t)(curDir->numSubDirs + 1));
			if (!newSubdirs)
			{
				sce_paf_free(childDir->name);
				sce_paf_free(childDir);
				return;
			}
			curDir->subdirs = newSubdirs;
			curDir->subdirs[curDir->numSubDirs++] = childDir;
			curDir = childDir;
		}
		else if (sce_paf_strcmp(curDir->name, regData[i].keyPath) == 0)
		{
			RegistryKey **newKeys = (RegistryKey **)sce_paf_realloc(
				curDir->keys, sizeof(RegistryKey *) * (size_t)(curDir->numKeys + 1));
			if (!newKeys)
				return;
			curDir->keys = newKeys;
			curDir->keys[curDir->numKeys++] = &regData[i];
			i++;
		}
		else
		{
			if (!curDir->parent)
				break;
			curDir = curDir->parent;
		}
	}
}

static void convert2hex(const char *buf, char *out, int len)
{
	for (int i = 0; i < len; i++)
	{
		unsigned char b = (unsigned char)buf[i];
		out[3 * i + 0] = kHexDigits[b >> 4];
		out[3 * i + 1] = kHexDigits[b & 0x0F];
		out[3 * i + 2] = ' ';
	}
	if (len > 0)
		out[3 * len - 1] = '\0';
	else
		out[0] = '\0';
}

static int convert2bin(char *out, int maxOutLen, const char *hexStr, int len)
{
	int cnt = 0;
	unsigned char tmp = 0;

	for (int i = 0; i < len; i++)
	{
		char c = hexStr[i];
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
			continue;

		if (c >= '0' && c <= '9')
			tmp = (unsigned char)((tmp << 4) | (c - '0'));
		else if (c >= 'A' && c <= 'F')
			tmp = (unsigned char)((tmp << 4) | (0x0A + c - 'A'));
		else if (c >= 'a' && c <= 'f')
			tmp = (unsigned char)((tmp << 4) | (0x0A + c - 'a'));
		else
			return -1;

		cnt++;
		if ((cnt & 1) == 0)
		{
			if (cnt / 2 > maxOutLen)
				return -1;
			out[cnt / 2 - 1] = (char)tmp;
			tmp = 0;
		}
	}

	if (cnt & 1)
		return -1;

	return cnt / 2;
}

static void formatPermissionRequirement(uint8_t perm, char *out, size_t outSize)
{
	// SceRegistryMgr permission bits from os0:kd/registry.db0:
	//   0x01 = Retail,  0x02 = Devkit,  0x10 = Testkit
	//   0x04 = Retail+QAF, 0x08 = Devkit+QAF, 0x20 = Testkit+QAF
	const uint8_t mask = (uint8_t)(perm & 0x3F);
	if (mask == 0)
	{
		sce_paf_snprintf(out, outSize, "Not supported");
		return;
	}

	const char *parts[4];
	int count = 0;
	const bool allQaf = ((mask & 0x2C) == 0x2C);

	if (allQaf)
	{
		if (mask & 0x01) parts[count++] = "Retail";
		if (mask & 0x02) parts[count++] = "Devkit";
		if (mask & 0x10) parts[count++] = "Testkit";
		parts[count++] = "QAF";

		if (count == 1)
		{
			sce_paf_snprintf(out, outSize, "QAF only");
			return;
		}
	}
	else if ((mask & 0x13) == 0)
	{
		if (mask & 0x04) parts[count++] = "Retail";
		if (mask & 0x08) parts[count++] = "Devkit";
		if (mask & 0x20) parts[count++] = "Testkit";

		if (count == 1)
			sce_paf_snprintf(out, outSize, "%s+QAF only", parts[0]);
		else if (count == 2)
			sce_paf_snprintf(out, outSize, "%s/%s + QAF", parts[0], parts[1]);
		else
			sce_paf_snprintf(out, outSize, "QAF only");
		return;
	}
	else
	{
		if (mask & 0x01)      parts[count++] = "Retail";
		else if (mask & 0x04) parts[count++] = "Retail+QAF";

		if (mask & 0x02)      parts[count++] = "Devkit";
		else if (mask & 0x08) parts[count++] = "Devkit+QAF";

		if (mask & 0x10)      parts[count++] = "Testkit";
		else if (mask & 0x20) parts[count++] = "Testkit+QAF";

		if (count == 1)
		{
			sce_paf_snprintf(out, outSize, "%s only", parts[0]);
			return;
		}
	}

	if (count == 2)
		sce_paf_snprintf(out, outSize, "%s / %s", parts[0], parts[1]);
	else if (count == 3)
		sce_paf_snprintf(out, outSize, "%s / %s / %s", parts[0], parts[1], parts[2]);
	else if (count == 4)
		sce_paf_snprintf(out, outSize, "%s / %s / %s / %s", parts[0], parts[1], parts[2], parts[3]);
	else
		sce_paf_snprintf(out, outSize, "Not supported");
}

static int readKeyFormatted(const char *dirPath, const RegistryKey *key, char *out, size_t outSize, bool forEdit)
{
	int ret = -1;
	out[0] = '\0';

	if (key->keyType == KEY_TYPE_INT)
	{
		int val = 0;
		ret = sceRegMgrGetKeyInt(dirPath, key->keyName, &val);
		if (ret >= 0)
			sce_paf_snprintf(out, outSize, "%d", val);
	}
	else if (key->keyType == KEY_TYPE_STR)
	{
		int readSize = key->keySize;
		if (readSize > kMaxValueBytes)
			readSize = kMaxValueBytes;
		if (readSize >= (int)outSize)
			readSize = (int)outSize - 1;
		if (readSize < 0)
			readSize = 0;
		sce_paf_memset(out, 0, outSize);
		ret = sceRegMgrGetKeyStr(dirPath, key->keyName, out, readSize);
	}
	else if (key->keyType == KEY_TYPE_BIN)
	{
		int readSize = key->keySize;
		if (readSize > kMaxValueBytes)
			readSize = kMaxValueBytes;
		if (readSize < 0)
			readSize = 0;

		char raw[kMaxValueBytes];
		sce_paf_memset(raw, 0, sizeof(raw));
		ret = sceRegMgrGetKeyBin(dirPath, key->keyName, raw, readSize);
		if (ret >= 0)
		{
			int maxHexBytes = ((int)outSize - 1) / 3;
			int showBytes = (readSize < maxHexBytes) ? readSize : maxHexBytes;
			convert2hex(raw, out, showBytes);
		}
	}

	if (ret < 0 && !forEdit)
	{
		if ((uint32_t)ret == 0x800D000EU)
			formatPermissionRequirement(key->keyPerm, out, outSize);
		else
			sce_paf_snprintf(out, outSize, "Error %08X", (uint32_t)ret);
	}

	return ret;
}

static void setWidgetUtf8(ui::Widget *w, const char *utf8)
{
	if (!w)
		return;
	paf::wstring wtext;
	common::Utf8ToUtf16(utf8, &wtext);
	w->SetString(wtext);
}

class RegistryBrowser;

struct DirPage
{
	RegistryDirectory *dir;
	ui::ListView *listView;
};

class DirItemFactory : public ui::listview::ItemFactory
{
public:
	DirItemFactory(RegistryBrowser *browser, RegistryDirectory *dir)
		: m_browser(browser), m_dir(dir)
	{
	}

	~DirItemFactory()
	{
	}

	ui::ListItem *Create(CreateParam& param);

	void Start(StartParam& param)
	{
		param.list_item->Show(common::transition::Type_Reset);
	}

	void Stop(StopParam& param)
	{
		param.list_item->Hide(common::transition::Type_Reset);
	}

private:
	RegistryBrowser *m_browser;
	RegistryDirectory *m_dir;
};

class RegistryBrowser
{
public:
	RegistryBrowser(Plugin *plugin, RegistryDirectory *root, int loadRet)
		: m_plugin(plugin),
		  m_mainScene(NULL),
		  m_listRoot(NULL),
		  m_topText(NULL),
		  m_backButton(NULL),
		  m_backVisible(false),
		  m_editScene(NULL),
		  m_editTextBox(NULL),
		  m_editErrorText(NULL),
		  m_editDir(NULL),
		  m_editKey(NULL),
		  m_editCellIndex(-1)
	{
		Plugin::PageOpenParam openParam;
		openParam.option = Plugin::PageOption_None;

		m_mainScene = m_plugin->PageOpen("page_main", openParam);
		m_listRoot = m_mainScene->FindChild("plane_list_root");
		m_topText = static_cast<ui::Text *>(m_mainScene->FindChild("text_top"));
		m_backButton = m_mainScene->FindChild("button_back");

		if (m_backButton)
		{
			m_backButton->Hide(common::transition::Type_Reset);
			m_backButton->SetKeycode(inputdevice::pad::Data::PAD_ESCAPE);
			m_backButton->AddEventCallback(ui::Button::CB_BTN_DECIDE, OnBackCB, this);
		}

		if (loadRet < 0)
		{
			char msg[160];
			sce_paf_snprintf(msg, sizeof(msg), "Error loading %s (0x%08X)", REGISTRY_DB_PATH, (uint32_t)loadRet);
			setWidgetUtf8(m_topText, msg);
			return;
		}

		PushDir(root);
	}

	Plugin *GetPlugin() const { return m_plugin; }

	void PushDir(RegistryDirectory *dir)
	{
		Plugin::TemplateOpenParam tmpParam;
		m_plugin->TemplateOpen(m_listRoot, "template_list_view", tmpParam);

		ui::ListView *listView = static_cast<ui::ListView *>(
			m_listRoot->GetChild(m_listRoot->GetChildrenNum() - 1));
		listView->SetItemFactory(new DirItemFactory(this, dir));
		listView->InsertSegment(0, 1);
		math::v4 cellSize(960.0f, 72.0f);
		listView->SetCellSizeDefault(0, cellSize);
		listView->SetSegmentLayoutType(0, ui::ListView::LAYOUT_TYPE_LIST);

		bool animateEnter = !m_pages.empty();
		if (animateEnter)
		{
			if (m_pages.size() > 1)
			{
				DirPage *older = m_pages[m_pages.size() - 2];
				common::transition::Do(0.0f, older->listView, common::transition::Type_18, false, false);
			}
			DirPage *prev = m_pages.back();
			prev->listView->SetActivate(false);
			common::transition::Do(0.0f, prev->listView, common::transition::Type_3D_SlideToBack1, false, false);
		}

		DirPage *page = new DirPage();
		page->dir = dir;
		page->listView = listView;
		m_pages.push_back(page);

		size_t totalItems = (size_t)(dir->numSubDirs + dir->numKeys);
		if (totalItems > 0)
			listView->InsertCell(0, 0, totalItems);

		if (animateEnter)
			common::transition::Do(0.0f, listView, common::transition::Type_3D_SlideFromFront, false, false);

		UpdateHeaderAndBackButton();
	}

	void PopDir()
	{
		if (m_pages.size() <= 1)
			return;

		DirPage *pageToPop = m_pages.back();
		pageToPop->listView->SetName(static_cast<uint32_t>(0));
		pageToPop->listView->SetActivate(false);
		common::transition::DoReverse(0.0f, pageToPop->listView,
		                              common::transition::Type_FadeinFast, true, false);
		delete pageToPop;
		m_pages.pop_back();

		DirPage *top = m_pages.back();
		top->listView->SetActivate(true);
		common::transition::DoReverse(0.0f, top->listView,
		                              common::transition::Type_3D_SlideToBack1, false, false);

		if (m_pages.size() > 1)
		{
			DirPage *under = m_pages[m_pages.size() - 2];
			common::transition::DoReverse(0.0f, under->listView,
			                              common::transition::Type_18, false, false);
		}

		UpdateHeaderAndBackButton();
	}

	void OnItemActivated(int32_t cellIndex)
	{
		if (m_pages.empty() || m_editScene != NULL)
			return;

		DirPage *page = m_pages.back();
		RegistryDirectory *dir = page->dir;

		if (cellIndex < 0)
			return;

		if (cellIndex < dir->numSubDirs)
		{
			PushDir(dir->subdirs[cellIndex]);
			return;
		}

		int keyIdx = cellIndex - dir->numSubDirs;
		if (keyIdx >= 0 && keyIdx < dir->numKeys)
			OpenEdit(dir, dir->keys[keyIdx], cellIndex);
	}

	void OpenEdit(RegistryDirectory *dir, RegistryKey *key, int32_t cellIndex)
	{
		if (m_editScene != NULL)
			return;

		char currentVal[kMaxValueBytes * 3 + 1];
		int ret = readKeyFormatted(dir->name, key, currentVal, sizeof(currentVal), true);
		if (ret < 0)
			return;

		// Skip binary values whose hex representation is too long for TextBox editing
		if (key->keyType == KEY_TYPE_BIN && key->keySize > 512)
			return;

		m_editDir = dir;
		m_editKey = key;
		m_editCellIndex = cellIndex;

		if (m_mainScene)
			m_mainScene->SetActivate(false);

		Plugin::PageOpenParam openParam;
		openParam.option = Plugin::PageOption_None;
		openParam.overwrite_draw_priority = 8;
		openParam.graphics_flag = 0x80;
		openParam.fade = true;
		openParam.fade_time_ms = 200.0f;
		m_editScene = m_plugin->PageOpen("page_edit", openParam);

		ui::Widget *editCard = m_editScene->FindChild("plane_edit_card");
		if (editCard)
			common::transition::Do(0.0f, editCard, common::transition::Type_Popup3, false, false);

		ui::Text *titleText = static_cast<ui::Text *>(m_editScene->FindChild("text_edit_title"));
		ui::Text *infoText = static_cast<ui::Text *>(m_editScene->FindChild("text_edit_info"));
		m_editTextBox = static_cast<ui::TextBox *>(m_editScene->FindChild("text_box_value"));
		m_editErrorText = static_cast<ui::Text *>(m_editScene->FindChild("text_edit_error"));
		ui::Widget *cancelBtn = m_editScene->FindChild("button_edit_cancel");
		ui::Widget *saveBtn = m_editScene->FindChild("button_edit_save");

		char fullName[640];
		sce_paf_snprintf(fullName, sizeof(fullName), "%s%s", dir->name, key->keyName);
		setWidgetUtf8(titleText, fullName);

		char infoBuf[160];
		if (key->keyType == KEY_TYPE_INT)
			sce_paf_snprintf(infoBuf, sizeof(infoBuf), "INT  |  Signed 32-bit integer");
		else if (key->keyType == KEY_TYPE_STR)
			sce_paf_snprintf(infoBuf, sizeof(infoBuf), "STR  |  Max %d bytes", (key->keySize > 0) ? (key->keySize - 1) : 0);
		else
			sce_paf_snprintf(infoBuf, sizeof(infoBuf), "BIN  |  Hex bytes (max %d bytes)", key->keySize);
		setWidgetUtf8(infoText, infoBuf);

		setWidgetUtf8(m_editErrorText, "");

		if (m_editTextBox)
		{
			uint32_t maxLen = 2048;
			if (key->keyType == KEY_TYPE_INT)
				maxLen = 16;
			else if (key->keyType == KEY_TYPE_STR && key->keySize > 0)
				maxLen = (uint32_t)(key->keySize - 1);
			else if (key->keyType == KEY_TYPE_BIN && key->keySize > 0)
				maxLen = (uint32_t)(key->keySize * 3);
			if (maxLen > 2048)
				maxLen = 2048;

			m_editTextBox->SetMaxLength(maxLen);
			setWidgetUtf8(m_editTextBox, currentVal);
			m_editTextBox->AddEventCallback(ui::TextBox::CB_TEXT_BOX_ENTER_PRESSED, OnEditEnterCB, this);
		}

		if (cancelBtn)
		{
			setWidgetUtf8(cancelBtn, "Cancel");
			cancelBtn->SetKeycode(inputdevice::pad::Data::PAD_ESCAPE);
			cancelBtn->AddEventCallback(ui::Button::CB_BTN_DECIDE, OnEditCancelCB, this);
		}

		if (saveBtn)
		{
			setWidgetUtf8(saveBtn, "Save");
			saveBtn->AddEventCallback(ui::Button::CB_BTN_DECIDE, OnEditSaveCB, this);
		}
	}

	void CloseEdit()
	{
		if (!m_editScene)
			return;

		if (m_editTextBox && m_editTextBox->IsEditing())
			m_editTextBox->EndEdit();

		ui::Widget *editCard = m_editScene->FindChild("plane_edit_card");
		if (editCard)
			common::transition::DoReverse(0.0f, editCard, common::transition::Type_Popup3, false, false);

		Plugin::PageCloseParam closeParam;
		closeParam.fade = true;
		closeParam.fade_time_ms = 200.0f;
		m_plugin->PageClose("page_edit", closeParam);

		m_editScene = NULL;
		m_editTextBox = NULL;
		m_editErrorText = NULL;
		m_editDir = NULL;
		m_editKey = NULL;
		m_editCellIndex = -1;

		if (m_mainScene)
			m_mainScene->SetActivate(true);
	}

	void SaveEdit()
	{
		if (!m_editScene || !m_editTextBox || !m_editDir || !m_editKey)
			return;

		if (m_editTextBox->IsEditing())
			m_editTextBox->EndEdit();

		paf::wstring wval;
		m_editTextBox->GetString(wval);
		paf::string utf8Val;
		common::Utf16ToUtf8(wval, &utf8Val);
		const char *input = utf8Val.c_str();

		int writeRet = -1;
		char errMsg[160];
		errMsg[0] = '\0';

		if (m_editKey->keyType == KEY_TYPE_INT)
		{
			const char *p = input;
			while (*p == ' ' || *p == '\t')
				p++;
			char *endptr = NULL;
			long long parsed = sce_paf_strtoll(p, &endptr, 10);
			while (endptr && (*endptr == ' ' || *endptr == '\t'))
				endptr++;
			if (endptr == p || (endptr && *endptr != '\0') ||
			    parsed < (long long)INT32_MIN || parsed > (long long)INT32_MAX)
			{
				sce_paf_snprintf(errMsg, sizeof(errMsg), "Invalid 32-bit integer value");
				setWidgetUtf8(m_editErrorText, errMsg);
				return;
			}
			writeRet = sceRegMgrSetKeyInt(m_editDir->name, m_editKey->keyName, (int)parsed);
		}
		else if (m_editKey->keyType == KEY_TYPE_STR)
		{
			size_t outLen = sce_paf_strlen(input) + 1;
			if ((int)outLen > m_editKey->keySize)
			{
				sce_paf_snprintf(errMsg, sizeof(errMsg), "String too long (max %d bytes)",
				                 (m_editKey->keySize > 0) ? (m_editKey->keySize - 1) : 0);
				setWidgetUtf8(m_editErrorText, errMsg);
				return;
			}
			writeRet = sceRegMgrSetKeyStr(m_editDir->name, m_editKey->keyName, const_cast<char *>(input), (int)outLen);
		}
		else if (m_editKey->keyType == KEY_TYPE_BIN)
		{
			char binBuf[kMaxValueBytes];
			int binLen = convert2bin(binBuf, sizeof(binBuf), input, (int)sce_paf_strlen(input));
			if (binLen <= 0)
			{
				sce_paf_snprintf(errMsg, sizeof(errMsg), "Invalid hex input (use pairs of hex digits)");
				setWidgetUtf8(m_editErrorText, errMsg);
				return;
			}
			if (binLen > m_editKey->keySize)
			{
				sce_paf_snprintf(errMsg, sizeof(errMsg), "Too many bytes (%d > max %d)", binLen, m_editKey->keySize);
				setWidgetUtf8(m_editErrorText, errMsg);
				return;
			}
			writeRet = sceRegMgrSetKeyBin(m_editDir->name, m_editKey->keyName, binBuf, binLen);
		}

		if (writeRet < 0)
		{
			sce_paf_snprintf(errMsg, sizeof(errMsg), "Error writing key: 0x%08X", (uint32_t)writeRet);
			setWidgetUtf8(m_editErrorText, errMsg);
			return;
		}

		RegistryDirectory *dir = m_editDir;
		RegistryKey *key = m_editKey;
		int32_t cellIndex = m_editCellIndex;

		CloseEdit();
		RefreshCellValue(dir, key, cellIndex);
	}

	static void OnItemButtonCB(int32_t, ui::Handler *self, ui::Event *, void *userdata)
	{
		RegistryBrowser *browser = static_cast<RegistryBrowser *>(userdata);
		ui::Widget *wdg = static_cast<ui::Widget *>(self);
		browser->OnItemActivated(static_cast<int32_t>(wdg->GetName().GetIDHash()));
	}

private:
	void RefreshCellValue(RegistryDirectory *dir, RegistryKey *key, int32_t cellIndex)
	{
		if (m_pages.empty() || cellIndex < 0)
			return;
		DirPage *page = m_pages.back();
		if (page->dir != dir)
			return;

		ui::ListItem *item = page->listView->GetListItem(0, cellIndex);
		if (!item)
			return;

		ui::Widget *valText = item->FindChild("text_item_value");
		if (!valText)
			return;

		char displayVal[256];
		readKeyFormatted(dir->name, key, displayVal, sizeof(displayVal), false);
		setWidgetUtf8(valText, displayVal);
	}

	void UpdateHeaderAndBackButton()
	{
		if (m_pages.empty())
			return;

		DirPage *top = m_pages.back();
		setWidgetUtf8(m_topText, top->dir->name);

		if (m_backButton)
		{
			bool shouldShow = (m_pages.size() > 1);
			if (shouldShow && !m_backVisible)
			{
				m_backButton->Show(common::transition::Type_Popup5);
				m_backVisible = true;
			}
			else if (!shouldShow && m_backVisible)
			{
				m_backButton->Hide(common::transition::Type_Popup5);
				m_backVisible = false;
			}
		}
	}

	static void OnBackCB(int32_t, ui::Handler *, ui::Event *, void *userdata)
	{
		static_cast<RegistryBrowser *>(userdata)->PopDir();
	}

	static void OnEditEnterCB(int32_t, ui::Handler *caller, ui::Event *, void *)
	{
		static_cast<ui::TextBox *>(caller)->EndEdit();
	}

	static void OnEditCancelCB(int32_t, ui::Handler *, ui::Event *, void *userdata)
	{
		static_cast<RegistryBrowser *>(userdata)->CloseEdit();
	}

	static void OnEditSaveCB(int32_t, ui::Handler *, ui::Event *, void *userdata)
	{
		static_cast<RegistryBrowser *>(userdata)->SaveEdit();
	}

	Plugin *m_plugin;
	ui::Scene *m_mainScene;
	ui::Widget *m_listRoot;
	ui::Text *m_topText;
	ui::Widget *m_backButton;
	bool m_backVisible;
	vector<DirPage *> m_pages;

	ui::Scene *m_editScene;
	ui::TextBox *m_editTextBox;
	ui::Text *m_editErrorText;
	RegistryDirectory *m_editDir;
	RegistryKey *m_editKey;
	int32_t m_editCellIndex;
};

ui::ListItem *DirItemFactory::Create(CreateParam& param)
{
	if (!param.list_view->GetName().GetIDHash())
		return new ui::ListItem(param.parent, 0);

	Plugin::TemplateOpenParam tmpParam;
	Plugin *plugin = m_browser->GetPlugin();

	int32_t idx = param.cell_index;
	if (idx < m_dir->numSubDirs)
	{
		RegistryDirectory *sub = m_dir->subdirs[idx];
		plugin->TemplateOpen(param.parent, "template_list_item_dir", tmpParam);
		ui::ListItem *item = static_cast<ui::ListItem *>(
			param.parent->GetChild(param.parent->GetChildrenNum() - 1));

		ui::Widget *btn = item->FindChild("button_item");
		ui::Widget *nameText = item->FindChild("text_item_name");
		ui::Widget *metaText = item->FindChild("text_item_meta");

		const char *relName = sub->name + sce_paf_strlen(m_dir->name);
		setWidgetUtf8(nameText, relName);

		char meta[32];
		sce_paf_snprintf(meta, sizeof(meta), "%d  >", sub->numSubDirs + sub->numKeys);
		setWidgetUtf8(metaText, meta);

		btn->SetName(static_cast<uint32_t>(idx));
		btn->AddEventCallback(ui::Button::CB_BTN_DECIDE, RegistryBrowser::OnItemButtonCB, m_browser);
		return item;
	}

	int keyIdx = idx - m_dir->numSubDirs;
	RegistryKey *key = m_dir->keys[keyIdx];
	plugin->TemplateOpen(param.parent, "template_list_item_key", tmpParam);
	ui::ListItem *item = static_cast<ui::ListItem *>(
		param.parent->GetChild(param.parent->GetChildrenNum() - 1));

	ui::Widget *btn = item->FindChild("button_item");
	ui::Widget *nameText = item->FindChild("text_item_name");
	ui::Widget *valText = item->FindChild("text_item_value");

	setWidgetUtf8(nameText, key->keyName);

	char displayVal[256];
	readKeyFormatted(m_dir->name, key, displayVal, sizeof(displayVal), false);
	setWidgetUtf8(valText, displayVal);

	btn->SetName(static_cast<uint32_t>(idx));
	btn->AddEventCallback(ui::Button::CB_BTN_DECIDE, RegistryBrowser::OnItemButtonCB, m_browser);
	return item;
}

static RegistryDirectory g_rootDir = { (char *)"/", NULL, 0, 0, NULL, NULL };
static int g_loadRet = -1;
static RegistryBrowser *g_browser = NULL;

static void onPluginStart(Plugin *plugin)
{
	if (!plugin)
		return;
	g_browser = new RegistryBrowser(plugin, &g_rootDir, g_loadRet);
}

static int appMain(void)
{
	g_loadRet = loadRegistryData();
	if (g_loadRet == 0)
		initializeRegistryDirectory(&g_rootDir);

	Framework::InitParam fwParam;
	fwParam.mode = Framework::Mode_Application;
	fwParam.surface_pool_size = 0x400000;
	fwParam.text_surface_pool_size = 0x100000;
	fwParam.graph_heap_size_on_main_memory = 0x100000;
	fwParam.allow_button_control = true;

	Framework *fw = new Framework(fwParam);
	if (fw)
	{
		fw->LoadCommonResourceSync();

		Plugin::InitParam pluginParam;
		pluginParam.name          = "registryeditor_plugin";
		pluginParam.caller_name   = "__main__";
		pluginParam.resource_file = "app0:/registryeditor_plugin.rco";
		pluginParam.init_func     = NULL;
		pluginParam.start_func    = onPluginStart;
		pluginParam.stop_func     = NULL;
		pluginParam.exit_func     = NULL;

		Plugin::LoadSync(pluginParam);
		fw->Run();
	}

	sceKernelExitProcess(0);
	return 0;
}

} // namespace

extern "C" {

typedef struct _ScePafInit
{
	SceSize global_heap_size;
	int a2;
	int a3;
	int cdlg_mode;
	int heap_opt_param1;
	int heap_opt_param2;
} ScePafInit;

int module_start(SceSize args, void *argp)
{
	(void)args;
	(void)argp;

	int load_res = 0xDEADBEEF;
	ScePafInit init_param;
	SceSysmoduleOpt sysmodule_opt;

	init_param.global_heap_size = 0x800000;
	init_param.a2               = 0xEA60;
	init_param.a3               = 0x40000;
	init_param.cdlg_mode        = 0;
	init_param.heap_opt_param1  = 0;
	init_param.heap_opt_param2  = 0;

	sysmodule_opt.flags  = 0;
	sysmodule_opt.result = &load_res;

	int res = sceSysmoduleLoadModuleInternalWithArg(
		SCE_SYSMODULE_INTERNAL_PAF, sizeof(init_param), &init_param, &sysmodule_opt);
	if ((res | load_res) != 0)
	{
		sceClibPrintf("[RegistryEditor] Failed to load PAF (0x%08X, 0x%08X)\n",
		              (uint32_t)res, (uint32_t)load_res);
		sceKernelExitProcess(res ? res : load_res);
		return SCE_KERNEL_START_FAILED;
	}

	appMain();
	return SCE_KERNEL_START_SUCCESS;
}

} // extern "C"
