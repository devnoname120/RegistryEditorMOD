#ifndef __REGS_H__
#define __REGS_H__

#include <stddef.h>
#include <stdint.h>

#define REGISTRY_DB_PATH "os0:kd/registry.db0"

typedef struct RegistryKey
{
	char *keyPath;
	char *keyName;
	int keyType;
	int keySize;
} RegistryKey;

extern int regDataSize;
extern RegistryKey *regData;

int parseRegistryDb(const uint8_t *data, size_t size);
int loadRegistryDataFromFile(const char *path);
int loadRegistryData(void);
void freeRegistryData(void);

#endif
