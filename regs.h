#ifndef __REGS_H__
#define __REGS_H__

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define REGISTRY_DB_PATH "os0:kd/registry.db0"

enum
{
	KEY_TYPE_INT = 0,
	KEY_TYPE_STR = 1,
	KEY_TYPE_BIN = 2,
};

typedef struct RegistryKey
{
	char *keyPath;
	char *keyName;
	int keyType;
	int keySize;
	uint8_t keyPerm;
} RegistryKey;

extern int regDataSize;
extern RegistryKey *regData;

int parseRegistryDb(const uint8_t *data, size_t size);
int loadRegistryDataFromFile(const char *path);
int loadRegistryData(void);
void freeRegistryData(void);

#ifdef __cplusplus
}
#endif

#endif
