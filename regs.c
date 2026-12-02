#include "regs.h"

#ifdef __vita__
#include <psp2/io/fcntl.h>

extern void *sce_paf_malloc(size_t size);
extern void *sce_paf_realloc(void *ptr, size_t new_size);
extern void sce_paf_free(void *ptr);
extern size_t sce_paf_strlen(const char *str);
extern void *sce_paf_memcpy(void *destination, const void *source, size_t num);
extern void *sce_paf_memset(void *ptr, int value, size_t num);
extern void *sce_paf_memchr(const void *ptr, int value, size_t num);
extern int sce_paf_strcmp(const char *str1, const char *str2);
extern char *sce_paf_strchr(const char *str, int character);
extern long sce_paf_strtol(const char *str, char **str_end, int base);
extern int sce_paf_snprintf(char *s, size_t n, const char *format, ...);
extern void sce_paf_qsort(void *ptr, size_t count, size_t size, int (*comp)(const void *, const void *));

#define REG_MALLOC   sce_paf_malloc
#define REG_REALLOC  sce_paf_realloc
#define REG_FREE     sce_paf_free
#define REG_STRLEN   sce_paf_strlen
#define REG_MEMCPY   sce_paf_memcpy
#define REG_MEMSET   sce_paf_memset
#define REG_MEMCHR   sce_paf_memchr
#define REG_STRCMP   sce_paf_strcmp
#define REG_STRCHR   sce_paf_strchr
#define REG_STRTOL   sce_paf_strtol
#define REG_SNPRINTF sce_paf_snprintf
#define REG_QSORT    sce_paf_qsort
#else
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REG_MALLOC   malloc
#define REG_REALLOC  realloc
#define REG_FREE     free
#define REG_STRLEN   strlen
#define REG_MEMCPY   memcpy
#define REG_MEMSET   memset
#define REG_MEMCHR   memchr
#define REG_STRCMP   strcmp
#define REG_STRCHR   strchr
#define REG_STRTOL   strtol
#define REG_SNPRINTF snprintf
#define REG_QSORT    qsort
#endif

static int isAsciiDigit(char c)
{
	return c >= '0' && c <= '9';
}

#define REGISTRY_DB_MAX_SIZE  (4 * 1024 * 1024)
#define REGISTRY_MAX_ID       65536
#define REGISTRY_MAX_DEPTH    16
#define REGISTRY_MAX_PATH_LEN 512

static const uint8_t REGISTRY_DB_KEY[16] = {
	0x89, 0xFA, 0x95, 0x48, 0xCB, 0x6D, 0x77, 0x9D,
	0xA2, 0x25, 0x34, 0xFD, 0xA9, 0x35, 0x59, 0x6E
};

int regDataSize = 0;
RegistryKey *regData = NULL;

typedef struct RegistryKeyList
{
	RegistryKey *items;
	int count;
	int capacity;
} RegistryKeyList;

static char *regStrdup(const char *s)
{
	size_t len = REG_STRLEN(s);
	char *copy = (char *)REG_MALLOC(len + 1);
	if (!copy)
		return NULL;
	REG_MEMCPY(copy, s, len + 1);
	return copy;
}

static void freeRegistryKeyList(RegistryKeyList *list)
{
	if (!list)
		return;
	for (int i = 0; i < list->count; i++)
	{
		REG_FREE(list->items[i].keyPath);
		REG_FREE(list->items[i].keyName);
	}
	REG_FREE(list->items);
	list->items = NULL;
	list->count = 0;
	list->capacity = 0;
}

static int appendRegistryKey(RegistryKeyList *list, const char *path, const char *name, int type, int size, uint8_t perm)
{
	if (list->count >= list->capacity)
	{
		int newCap = (list->capacity == 0) ? 256 : list->capacity * 2;
		RegistryKey *newItems = (RegistryKey *)REG_REALLOC(list->items, sizeof(RegistryKey) * (size_t)newCap);
		if (!newItems)
			return -1;
		list->items = newItems;
		list->capacity = newCap;
	}

	char *pathCopy = regStrdup(path);
	char *nameCopy = regStrdup(name);
	if (!pathCopy || !nameCopy)
	{
		REG_FREE(pathCopy);
		REG_FREE(nameCopy);
		return -1;
	}

	list->items[list->count].keyPath = pathCopy;
	list->items[list->count].keyName = nameCopy;
	list->items[list->count].keyType = type;
	list->items[list->count].keySize = size;
	list->items[list->count].keyPerm = perm;
	list->count++;
	return 0;
}

static int parseNumberRange(const char *seg, int *loOut, int *hiOut, int *widthOut)
{
	const char *p = seg;
	int lo = 0, hi = 0;
	int d1 = 0, d2 = 0;

	while (isAsciiDigit(*p))
	{
		lo = lo * 10 + (*p - '0');
		p++;
		d1++;
		if (d1 > 4)
			return 0;
	}
	if (d1 == 0 || *p != '-')
		return 0;
	p++;

	while (isAsciiDigit(*p))
	{
		hi = hi * 10 + (*p - '0');
		p++;
		d2++;
		if (d2 > 4)
			return 0;
	}
	if (d2 == 0 || *p != '/' || p[1] != '\0')
		return 0;
	if (lo > hi || hi > 9999)
		return 0;

	*loOut = lo;
	*hiOut = hi;
	*widthOut = (d1 >= d2) ? d1 : d2;
	return 1;
}

static int expandAndAddKeys(RegistryKeyList *list,
                            const char **catSegments,
                            int catCount,
                            int idx,
                            char *pathBuf,
                            size_t pathLen,
                            const char *keyName,
                            int keyType,
                            int keySize,
                            uint8_t keyPerm)
{
	if (idx == catCount)
	{
		pathBuf[pathLen] = '\0';
		return appendRegistryKey(list, pathBuf, keyName, keyType, keySize, keyPerm);
	}

	const char *seg = catSegments[idx];
	int lo = 0, hi = 0, width = 2;

	if (parseNumberRange(seg, &lo, &hi, &width))
	{
		char numSeg[16];
		for (int n = lo; n <= hi; n++)
		{
			int segLen = REG_SNPRINTF(numSeg, sizeof(numSeg), "%0*d/", width, n);
			if (segLen <= 0 || pathLen + (size_t)segLen >= REGISTRY_MAX_PATH_LEN)
				return -1;
			REG_MEMCPY(pathBuf + pathLen, numSeg, (size_t)segLen);
			if (expandAndAddKeys(list, catSegments, catCount, idx + 1,
			                     pathBuf, pathLen + (size_t)segLen,
			                     keyName, keyType, keySize, keyPerm) < 0)
				return -1;
		}
		return 0;
	}

	size_t segLen = REG_STRLEN(seg);
	int needsSlash = (segLen == 0 || seg[segLen - 1] != '/');
	if (pathLen + segLen + (size_t)needsSlash >= REGISTRY_MAX_PATH_LEN)
		return -1;

	REG_MEMCPY(pathBuf + pathLen, seg, segLen);
	size_t newLen = pathLen + segLen;
	if (needsSlash)
		pathBuf[newLen++] = '/';

	return expandAndAddKeys(list, catSegments, catCount, idx + 1,
	                        pathBuf, newLen, keyName, keyType, keySize, keyPerm);
}

static int compareRegistryKeys(const void *a, const void *b)
{
	const RegistryKey *ka = (const RegistryKey *)a;
	const RegistryKey *kb = (const RegistryKey *)b;
	int cmp = REG_STRCMP(ka->keyPath, kb->keyPath);
	if (cmp != 0)
		return cmp;
	return REG_STRCMP(ka->keyName, kb->keyName);
}

void freeRegistryData(void)
{
	if (regData)
	{
		for (int i = 0; i < regDataSize; i++)
		{
			REG_FREE(regData[i].keyPath);
			REG_FREE(regData[i].keyName);
		}
		REG_FREE(regData);
		regData = NULL;
	}
	regDataSize = 0;
}

int parseRegistryDb(const uint8_t *data, size_t size)
{
	enum
	{
		SECTION_NONE = 0,
		SECTION_BASE,
		SECTION_REG_BAS,
		SECTION_OTHER
	};

	freeRegistryData();

	if (!data || size == 0)
		return -1;

	/* Leading comment lines starting with ';' are stored in plaintext */
	size_t pos = 0;
	while (pos < size && data[pos] == ';')
	{
		while (pos < size && data[pos] != '\n')
			pos++;
		if (pos < size && data[pos] == '\n')
			pos++;
	}

	if (pos >= size)
		return -1;

	size_t encSize = size - pos;
	char *dec = (char *)REG_MALLOC(encSize + 1);
	if (!dec)
		return -1;

	for (size_t i = 0; i < encSize; i++)
		dec[i] = (char)(data[pos + i] ^ REGISTRY_DB_KEY[i & 0x0F]);
	dec[encSize] = '\0';

	char **baseNames = NULL;
	int baseCap = 0;
	RegistryKeyList keys = { NULL, 0, 0 };
	int section = SECTION_NONE;
	int ret = 0;

	char *cursor = dec;
	char *end = dec + encSize;

	while (cursor < end)
	{
		char *line = cursor;
		char *nl = (char *)REG_MEMCHR(cursor, '\n', (size_t)(end - cursor));
		if (nl)
		{
			*nl = '\0';
			cursor = nl + 1;
		}
		else
		{
			cursor = end;
		}

		/* Strip trailing CR and whitespace */
		size_t len = REG_STRLEN(line);
		while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == ' ' || line[len - 1] == '\t'))
			line[--len] = '\0';

		if (len == 0 || line[0] == ';')
			continue;

		if (line[0] == '[')
		{
			if (REG_STRCMP(line, "[BASE") == 0 || REG_STRCMP(line, "[BASE]") == 0)
				section = SECTION_BASE;
			else if (REG_STRCMP(line, "[REG-BAS") == 0 || REG_STRCMP(line, "[REG-BAS]") == 0)
				section = SECTION_REG_BAS;
			else
				section = SECTION_OTHER;
			continue;
		}

		if (section == SECTION_BASE)
		{
			char *eq = REG_STRCHR(line, '=');
			if (!eq)
				continue;
			*eq = '\0';

			char *endptr = NULL;
			long id = REG_STRTOL(line, &endptr, 10);
			if (endptr == line || *endptr != '\0' || id <= 0 || id >= REGISTRY_MAX_ID)
				continue;

			if ((int)id >= baseCap)
			{
				int newCap = (baseCap == 0) ? 1024 : baseCap;
				while (newCap <= (int)id)
					newCap *= 2;
				char **newBase = (char **)REG_REALLOC(baseNames, sizeof(char *) * (size_t)newCap);
				if (!newBase)
				{
					ret = -1;
					goto cleanup;
				}
				REG_MEMSET(newBase + baseCap, 0, sizeof(char *) * (size_t)(newCap - baseCap));
				baseNames = newBase;
				baseCap = newCap;
			}
			baseNames[id] = eq + 1;
		}
		else if (section == SECTION_REG_BAS)
		{
			char *eq = REG_STRCHR(line, '=');
			if (!eq)
				continue;
			*eq = '\0';

			int ids[REGISTRY_MAX_DEPTH];
			int depth = 0;
			const char *p = line;
			if (*p != '/')
				continue;

			int validPath = 1;
			while (*p == '/')
			{
				p++;
				if (depth >= REGISTRY_MAX_DEPTH || !isAsciiDigit(*p))
				{
					validPath = 0;
					break;
				}
				char *endptr = NULL;
				long id = REG_STRTOL(p, &endptr, 10);
				if (endptr == p || id <= 0 || id >= baseCap || !baseNames[id])
				{
					validPath = 0;
					break;
				}
				ids[depth++] = (int)id;
				p = endptr;
			}
			if (!validPath || *p != '\0' || depth < 1)
				continue;

			const char *val = eq + 1;
			char *endptr = NULL;
			long keyType = REG_STRTOL(val, &endptr, 10);
			if (endptr == val || *endptr != ':' || keyType < 0 || keyType > 2)
				continue;

			val = endptr + 1;
			long keySize = REG_STRTOL(val, &endptr, 10);
			if (endptr == val || (*endptr != ':' && *endptr != '\0') || keySize < 0)
				continue;

			/* Field 4 (after type:size:f2:attr:) is the unit/QAF permission bitmask */
			uint8_t keyPerm = 0;
			const char *fp = endptr;
			for (int fieldIdx = 2; fieldIdx <= 4 && fp && *fp == ':'; fieldIdx++)
			{
				fp++;
				char *fend = NULL;
				long fval = REG_STRTOL(fp, &fend, 10);
				if (fend == fp)
					break;
				if (fieldIdx == 4 && fval >= 0 && fval <= 0xFF)
					keyPerm = (uint8_t)fval;
				fp = fend;
			}

			const char *catSegments[REGISTRY_MAX_DEPTH];
			int catCount = depth - 1;
			for (int i = 0; i < catCount; i++)
				catSegments[i] = baseNames[ids[i]];
			const char *keyName = baseNames[ids[depth - 1]];

			char pathBuf[REGISTRY_MAX_PATH_LEN];
			pathBuf[0] = '/';
			if (expandAndAddKeys(&keys, catSegments, catCount, 0,
			                     pathBuf, 1, keyName, (int)keyType, (int)keySize, keyPerm) < 0)
			{
				ret = -1;
				goto cleanup;
			}
		}
	}

	if (keys.count == 0)
	{
		ret = -1;
		goto cleanup;
	}

	REG_QSORT(keys.items, (size_t)keys.count, sizeof(RegistryKey), compareRegistryKeys);

	regData = keys.items;
	regDataSize = keys.count;
	keys.items = NULL;
	keys.count = 0;
	keys.capacity = 0;

cleanup:
	freeRegistryKeyList(&keys);
	REG_FREE(baseNames);
	REG_FREE(dec);
	return ret;
}

#ifdef __vita__

int loadRegistryDataFromFile(const char *path)
{
	SceUID fd = sceIoOpen(path, SCE_O_RDONLY, 0);
	if (fd < 0)
		return fd;

	size_t capacity = 65536;
	SceOff fileSize = sceIoLseek(fd, 0, SCE_SEEK_END);
	if (fileSize > 0 && fileSize <= REGISTRY_DB_MAX_SIZE)
	{
		capacity = (size_t)fileSize + 1;
		if (capacity > REGISTRY_DB_MAX_SIZE)
			capacity = REGISTRY_DB_MAX_SIZE;
		if (sceIoLseek(fd, 0, SCE_SEEK_SET) < 0)
		{
			sceIoClose(fd);
			return -1;
		}
	}
	else if (fileSize > REGISTRY_DB_MAX_SIZE)
	{
		sceIoClose(fd);
		return -1;
	}
	else
	{
		sceIoLseek(fd, 0, SCE_SEEK_SET);
	}

	uint8_t *buf = (uint8_t *)REG_MALLOC(capacity);
	if (!buf)
	{
		sceIoClose(fd);
		return -1;
	}

	size_t totalRead = 0;
	for (;;)
	{
		if (totalRead == capacity)
		{
			if (capacity >= REGISTRY_DB_MAX_SIZE)
			{
				REG_FREE(buf);
				sceIoClose(fd);
				return -1;
			}
			size_t newCap = capacity * 2;
			if (newCap > REGISTRY_DB_MAX_SIZE)
				newCap = REGISTRY_DB_MAX_SIZE;
			uint8_t *newBuf = (uint8_t *)REG_REALLOC(buf, newCap);
			if (!newBuf)
			{
				REG_FREE(buf);
				sceIoClose(fd);
				return -1;
			}
			buf = newBuf;
			capacity = newCap;
		}

		SceSSize n = sceIoRead(fd, buf + totalRead, capacity - totalRead);
		if (n < 0)
		{
			REG_FREE(buf);
			sceIoClose(fd);
			return (int)n;
		}
		if (n == 0)
			break;
		totalRead += (size_t)n;
	}

	sceIoClose(fd);

	int ret = parseRegistryDb(buf, totalRead);
	REG_FREE(buf);
	return ret;
}

#else

int loadRegistryDataFromFile(const char *path)
{
	FILE *fp = fopen(path, "rb");
	if (!fp)
		return -1;

	size_t capacity = 65536;
	uint8_t *buf = (uint8_t *)malloc(capacity);
	if (!buf)
	{
		fclose(fp);
		return -1;
	}

	size_t totalRead = 0;
	for (;;)
	{
		if (totalRead == capacity)
		{
			if (capacity >= REGISTRY_DB_MAX_SIZE)
			{
				free(buf);
				fclose(fp);
				return -1;
			}
			size_t newCap = capacity * 2;
			if (newCap > REGISTRY_DB_MAX_SIZE)
				newCap = REGISTRY_DB_MAX_SIZE;
			uint8_t *newBuf = (uint8_t *)realloc(buf, newCap);
			if (!newBuf)
			{
				free(buf);
				fclose(fp);
				return -1;
			}
			buf = newBuf;
			capacity = newCap;
		}

		size_t n = fread(buf + totalRead, 1, capacity - totalRead, fp);
		if (n == 0)
		{
			if (ferror(fp))
			{
				free(buf);
				fclose(fp);
				return -1;
			}
			break;
		}
		totalRead += n;
	}

	fclose(fp);

	int ret = parseRegistryDb(buf, totalRead);
	free(buf);
	return ret;
}

#endif

int loadRegistryData(void)
{
	return loadRegistryDataFromFile(REGISTRY_DB_PATH);
}
