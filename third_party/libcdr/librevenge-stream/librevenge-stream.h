// See librevenge.h beside this folder.
#pragma once
namespace librevenge {
enum RVNG_SEEK_TYPE { RVNG_SEEK_CUR, RVNG_SEEK_SET, RVNG_SEEK_END };
class RVNGInputStream {
 public:
  virtual ~RVNGInputStream() {}
  virtual bool isStructured() = 0;
  virtual unsigned subStreamCount() = 0;
  virtual const char* subStreamName(unsigned) = 0;
  virtual bool existsSubStream(const char*) = 0;
  virtual RVNGInputStream* getSubStreamByName(const char*) = 0;
  virtual RVNGInputStream* getSubStreamById(unsigned) = 0;
  virtual const unsigned char* read(unsigned long count, unsigned long& got) = 0;
  virtual int seek(long offset, RVNG_SEEK_TYPE from) = 0;
  virtual long tell() = 0;
  virtual bool isEnd() = 0;
};
}  // namespace librevenge
