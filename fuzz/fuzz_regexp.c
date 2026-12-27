/* Copyright 2020 Google Inc.

 Licensed under the Apache License, Version 2.0 (the "License");
 you may not use this file except in compliance with the License.
 You may obtain a copy of the License at

 http://www.apache.org/licenses/LICENSE-2.0

 Unless required by applicable law or agreed to in writing, software
 distributed under the License is distributed on an "AS IS" BASIS,
 WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 See the License for the specific language governing permissions and
 limitations under the License.
 */

#include "regexp/libregexp.h"
#include "libc/libc.h"

static int nbinterrupts = 0;

int lreCheckStackOverflow(void *opaque, size_t allocaSize) { return 0; }

void *lreReallocate(void *opaque, void *pointer, size_t size)
{
    return realloc(pointer, size);
}

int lreCheckTimeout(void *opaque)
 {
    nbinterrupts++;
    return (nbinterrupts > 100);
 }

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    int length, returnValue, i;
    uint8_t *byteCode;
    char error_msg[64];
    const uint8_t *input;
    uint8_t *capture[255 * 2];
    size_t size1 = size;

    //Splits buffer into 2 sub buffers delimited by null character
    for (i = 0; i < size; i++) {
        if (data[i] == 0) {
            size1 = i;
            break;
        }
    }
    if (size1 == size) {
        //missing delimiter
        return 0;
    }
    byteCode = lreCompile(&length, error_msg, sizeof(error_msg), (const char *) data,
                     size1, 0, NULL);
    if (!byteCode) {
        return 0;
    }
    input = data + size1 + 1;
    returnValue = lreExec(capture, byteCode, input, 0, size - (size1 + 1), 0, NULL);
    if (returnValue == 1) {
        lreGetCaptureCount(byteCode);
    }
    free(byteCode);

    return 0;
}
