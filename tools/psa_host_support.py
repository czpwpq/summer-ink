"""Link host regressions to a native TF-PSA-Crypto build (the ESP-IDF API).

Set PSA_HOST_SOURCE, PSA_HOST_BUILD and PSA_HOST_CONFIG to the matching native
library's paths. No cryptographic mocks are used by these tests.
"""
import os
from pathlib import Path

def options(temp):
    source=Path(os.environ['PSA_HOST_SOURCE']);build=Path(os.environ['PSA_HOST_BUILD'])
    config=os.environ['PSA_HOST_CONFIG'].replace('\\','/')
    (temp/'esp_random.h').write_text('static void esp_fill_random(void *p,size_t n){for(size_t i=0;i<n;i++)((uint8_t*)p)[i]=(uint8_t)i;}\n')
    return ['-I'+str(temp),'-I'+str(build/'include'),'-I'+str(source/'include'),'-I'+str(source/'drivers/builtin/include'),'-DTF_PSA_CRYPTO_CONFIG_FILE="'+config+'"'],[str(p) for p in build.rglob('lib*.a')]+(['-lbcrypt'] if os.name=='nt' else [])
