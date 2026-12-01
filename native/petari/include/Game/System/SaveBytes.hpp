#pragma once

#include "Game/System/OldSave.hpp"
#include <nebula_types.h>

// A save's bytes, written or read in order over the caller's buffer, never past its end. Writes are host order
// (little-endian on every platform the game runs on); scalar reads are host order, or the old save's while one is
// converted.
class SaveWriter {
public:
    SaveWriter(void* pBuffer, s32 size) : mBuffer(static_cast< u8* >(pBuffer)), mSize(size), mPosition(0), mOver(false) {
    }

    // The bytes, whole, or none and the writer over: nothing is written past the buffer's end.
    void write(const void* pSrc, s32 size) {
        u8* const pDst = take(size);
        if (pDst != nullptr && size > 0) {
            __builtin_memcpy(pDst, pSrc, size);
        }
    }
    void writeU8(u8 value) {
        write(&value, sizeof(value));
    }
    void writeU32(u32 value) {
        write(&value, sizeof(value));
    }
    void writeS32(s32 value) {
        write(&value, sizeof(value));
    }
    void writeS64(s64 value) {
        write(&value, sizeof(value));
    }
    void writeF32(f32 value) {
        write(&value, sizeof(value));
    }
    // A name: its length in bytes, the bytes and a zero after them.
    void writeName(const char* pName) {
        u32 length = 0;
        while (pName[length] != '\0') {
            length++;
        }
        writeU32(length);
        write(pName, static_cast< s32 >(length + 1));
    }

    // Room for `size` bytes at the cursor, the cursor past them; null and the writer over when they do not fit.
    u8* take(s32 size) {
        if (mOver || size < 0 || size > mSize - mPosition) {
            mOver = true;
            return nullptr;
        }
        u8* const pAt = mBuffer + mPosition;
        mPosition += size;
        return pAt;
    }

    u8* getBuffer() const {
        return mBuffer;
    }
    s32 getPosition() const {
        return mPosition;
    }
    s32 getAvailable() const {
        return mSize - mPosition;
    }
    // A write did not fit: what is in the buffer is not the whole data.
    bool isOver() const {
        return mOver;
    }

private:
    u8* mBuffer;
    s32 mSize;
    s32 mPosition;
    bool mOver;
};

class SaveReader {
public:
    SaveReader(const void* pBuffer, s32 size) : mBuffer(static_cast< const u8* >(pBuffer)), mSize(size), mPosition(0), mOver(false) {
    }

    // Returns the bytes read. Bytes and anything not a scalar below come as they are. A read past the end reads what
    // is left, and the reader is over.
    s32 read(void* pDest, s32 size) {
        if (mPosition + size > mSize) {
            size = mSize - mPosition;
            mOver = true;
        }
        if (size > 0) {
            __builtin_memcpy(pDest, mBuffer + mPosition, size);
            mPosition += size;
        }
        return size;
    }
    s32 read(u16* pDest, s32 size) {
        return readScalars(pDest, size);
    }
    s32 read(s16* pDest, s32 size) {
        return readScalars(pDest, size);
    }
    s32 read(u32* pDest, s32 size) {
        return readScalars(pDest, size);
    }
    s32 read(s32* pDest, s32 size) {
        return readScalars(pDest, size);
    }
    s32 read(u64* pDest, s32 size) {
        return readScalars(pDest, size);
    }
    s32 read(s64* pDest, s32 size) {
        return readScalars(pDest, size);
    }
    s32 read(f32* pDest, s32 size) {
        return readScalars(pDest, size);
    }
    s32 read(f64* pDest, s32 size) {
        return readScalars(pDest, size);
    }
    u8 readU8() {
        u8 value = 0;
        read(&value, sizeof(value));
        return value;
    }
    u16 readU16() {
        u16 value = 0;
        read(&value, sizeof(value));
        return value;
    }
    u32 readU32() {
        u32 value = 0;
        read(&value, sizeof(value));
        return value;
    }
    s32 readS32() {
        s32 value = 0;
        read(&value, sizeof(value));
        return value;
    }
    s64 readS64() {
        s64 value = 0;
        read(&value, sizeof(value));
        return value;
    }
    f32 readF32() {
        f32 value = 0.0f;
        read(&value, sizeof(value));
        return value;
    }
    // A name SaveWriter::writeName wrote, in the buffer (it lasts as long as the buffer); null, and the reader over,
    // when its length, its bytes and its zero do not lie in what is left or a zero comes before its end.
    const char* readName() {
        const u32 length = readU32();
        if (mOver || length >= static_cast< u32 >(mSize - mPosition)) {
            mOver = true;
            return nullptr;
        }
        const char* const pName = reinterpret_cast< const char* >(mBuffer + mPosition);
        for (u32 i = 0; i < length; i++) {
            if (pName[i] == '\0') {
                mOver = true;
                return nullptr;
            }
        }
        if (pName[length] != '\0') {
            mOver = true;
            return nullptr;
        }
        mPosition += static_cast< s32 >(length + 1);
        return pName;
    }

    void skip(s32 size) {
        if (size > mSize - mPosition) {
            mOver = true;
        }
        mPosition = clamp(mPosition + size);
    }

    const u8* getCursor() const {
        return mBuffer + mPosition;
    }
    s32 getPosition() const {
        return mPosition;
    }
    s32 getAvailable() const {
        return mSize - mPosition;
    }
    // A read ran past the end, or a name did not hold together.
    bool isOver() const {
        return mOver;
    }

private:
    // Every whole element is converted, read or not (a short read leaves the rest as it was).
    template < typename T >
    s32 readScalars(T* pDest, s32 size) {
        const s32 got = read(static_cast< void* >(pDest), size);
        if (gOldSaveOrder && size % static_cast< s32 >(sizeof(T)) == 0) {
            for (s32 i = 0; i < size / static_cast< s32 >(sizeof(T)); i++) {
                pDest[i] = saveScalar(pDest[i]);
            }
        }
        return got;
    }
    s32 clamp(s32 position) const {
        return position < 0 ? 0 : position > mSize ? mSize : position;
    }

    const u8* mBuffer;
    s32 mSize;
    s32 mPosition;
    bool mOver;
};
