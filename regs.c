#include "regs.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __vita__
#include <psp2/io/fcntl.h>
#endif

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
	size_t len = strlen(s);
	char *copy = (char *)malloc(len + 1);
	if (!copy)
		return NULL;
	memcpy(copy, s, len + 1);
	return copy;
}

static void freeRegistryKeyList(RegistryKeyList *list)
{
	if (!list)
		return;
	for (int i = 0; i < list->count; i++)
	{
		free(list->items[i].keyPath);
		free(list->items[i].keyName);
	}
	free(list->items);
	list->items = NULL;
	list->count = 0;
	list->capacity = 0;
}

static int appendRegistryKey(RegistryKeyList *list, const char *path, const char *name, int type, int size)
{
	if (list->count >= list->capacity)
	{
		int newCap = (list->capacity == 0) ? 256 : list->capacity * 2;
		RegistryKey *newItems = (RegistryKey *)realloc(list->items, sizeof(RegistryKey) * (size_t)newCap);
		if (!newItems)
			return -1;
		list->items = newItems;
		list->capacity = newCap;
	}

	char *pathCopy = regStrdup(path);
	char *nameCopy = regStrdup(name);
	if (!pathCopy || !nameCopy)
	{
		free(pathCopy);
		free(nameCopy);
		return -1;
	}

	list->items[list->count].keyPath = pathCopy;
	list->items[list->count].keyName = nameCopy;
	list->items[list->count].keyType = type;
	list->items[list->count].keySize = size;
	list->count++;
	return 0;
}

static int parseNumberRange(const char *seg, int *loOut, int *hiOut, int *widthOut)
{
	const char *p = seg;
	int lo = 0, hi = 0;
	int d1 = 0, d2 = 0;

	while (isdigit((unsigned char)*p))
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

	while (isdigit((unsigned char)*p))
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
                            int keySize)
{
	if (idx == catCount)
	{
		pathBuf[pathLen] = '\0';
		return appendRegistryKey(list, pathBuf, keyName, keyType, keySize);
	}

	const char *seg = catSegments[idx];
	int lo = 0, hi = 0, width = 2;

	if (parseNumberRange(seg, &lo, &hi, &width))
	{
		char numSeg[16];
		for (int n = lo; n <= hi; n++)
		{
			int segLen = snprintf(numSeg, sizeof(numSeg), "%0*d/", width, n);
			if (segLen <= 0 || pathLen + (size_t)segLen >= REGISTRY_MAX_PATH_LEN)
				return -1;
			memcpy(pathBuf + pathLen, numSeg, (size_t)segLen);
			if (expandAndAddKeys(list, catSegments, catCount, idx + 1,
			                     pathBuf, pathLen + (size_t)segLen,
			                     keyName, keyType, keySize) < 0)
				return -1;
		}
		return 0;
	}

	size_t segLen = strlen(seg);
	int needsSlash = (segLen == 0 || seg[segLen - 1] != '/');
	if (pathLen + segLen + (size_t)needsSlash >= REGISTRY_MAX_PATH_LEN)
		return -1;

	memcpy(pathBuf + pathLen, seg, segLen);
	size_t newLen = pathLen + segLen;
	if (needsSlash)
		pathBuf[newLen++] = '/';

	return expandAndAddKeys(list, catSegments, catCount, idx + 1,
	                        pathBuf, newLen, keyName, keyType, keySize);
}

static int compareRegistryKeys(const void *a, const void *b)
{
	const RegistryKey *ka = (const RegistryKey *)a;
	const RegistryKey *kb = (const RegistryKey *)b;
	int cmp = strcmp(ka->keyPath, kb->keyPath);
	if (cmp != 0)
		return cmp;
	return strcmp(ka->keyName, kb->keyName);
}

void freeRegistryData(void)
{
	if (regData)
	{
		for (int i = 0; i < regDataSize; i++)
		{
			free(regData[i].keyPath);
			free(regData[i].keyName);
		}
		free(regData);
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
	char *dec = (char *)malloc(encSize + 1);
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
		char *nl = (char *)memchr(cursor, '\n', (size_t)(end - cursor));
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
		size_t len = strlen(line);
		while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == ' ' || line[len - 1] == '\t'))
			line[--len] = '\0';

		if (len == 0 || line[0] == ';')
			continue;

		if (line[0] == '[')
		{
			if (strcmp(line, "[BASE") == 0 || strcmp(line, "[BASE]") == 0)
				section = SECTION_BASE;
			else if (strcmp(line, "[REG-BAS") == 0 || strcmp(line, "[REG-BAS]") == 0)
				section = SECTION_REG_BAS;
			else
				section = SECTION_OTHER;
			continue;
		}

		if (section == SECTION_BASE)
		{
			char *eq = strchr(line, '=');
			if (!eq)
				continue;
			*eq = '\0';

			char *endptr = NULL;
			long id = strtol(line, &endptr, 10);
			if (endptr == line || *endptr != '\0' || id <= 0 || id >= REGISTRY_MAX_ID)
				continue;

			if ((int)id >= baseCap)
			{
				int newCap = (baseCap == 0) ? 1024 : baseCap;
				while (newCap <= (int)id)
					newCap *= 2;
				char **newBase = (char **)realloc(baseNames, sizeof(char *) * (size_t)newCap);
				if (!newBase)
				{
					ret = -1;
					goto cleanup;
				}
				memset(newBase + baseCap, 0, sizeof(char *) * (size_t)(newCap - baseCap));
				baseNames = newBase;
				baseCap = newCap;
			}
			baseNames[id] = eq + 1;
		}
		else if (section == SECTION_REG_BAS)
		{
			char *eq = strchr(line, '=');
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
				if (depth >= REGISTRY_MAX_DEPTH || !isdigit((unsigned char)*p))
				{
					validPath = 0;
					break;
				}
				char *endptr = NULL;
				long id = strtol(p, &endptr, 10);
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
			long keyType = strtol(val, &endptr, 10);
			if (endptr == val || *endptr != ':' || keyType < 0 || keyType > 2)
				continue;

			val = endptr + 1;
			long keySize = strtol(val, &endptr, 10);
			if (endptr == val || (*endptr != ':' && *endptr != '\0') || keySize < 0)
				continue;

			const char *catSegments[REGISTRY_MAX_DEPTH];
			int catCount = depth - 1;
			for (int i = 0; i < catCount; i++)
				catSegments[i] = baseNames[ids[i]];
			const char *keyName = baseNames[ids[depth - 1]];

			char pathBuf[REGISTRY_MAX_PATH_LEN];
			pathBuf[0] = '/';
			if (expandAndAddKeys(&keys, catSegments, catCount, 0,
			                     pathBuf, 1, keyName, (int)keyType, (int)keySize) < 0)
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

	qsort(keys.items, (size_t)keys.count, sizeof(RegistryKey), compareRegistryKeys);

	regData = keys.items;
	regDataSize = keys.count;
	keys.items = NULL;
	keys.count = 0;
	keys.capacity = 0;

cleanup:
	freeRegistryKeyList(&keys);
	free(baseNames);
	free(dec);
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

	uint8_t *buf = (uint8_t *)malloc(capacity);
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
				free(buf);
				sceIoClose(fd);
				return -1;
			}
			size_t newCap = capacity * 2;
			if (newCap > REGISTRY_DB_MAX_SIZE)
				newCap = REGISTRY_DB_MAX_SIZE;
			uint8_t *newBuf = (uint8_t *)realloc(buf, newCap);
			if (!newBuf)
			{
				free(buf);
				sceIoClose(fd);
				return -1;
			}
			buf = newBuf;
			capacity = newCap;
		}

		SceSSize n = sceIoRead(fd, buf + totalRead, capacity - totalRead);
		if (n < 0)
		{
			free(buf);
			sceIoClose(fd);
			return (int)n;
		}
		if (n == 0)
			break;
		totalRead += (size_t)n;
	}

	sceIoClose(fd);

	int ret = parseRegistryDb(buf, totalRead);
	free(buf);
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
