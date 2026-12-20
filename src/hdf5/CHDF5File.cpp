/*
  libmedio - C++ I/O Library for loading/saving medical data formats
             https://github.com/hzdr-MedImaging/libmedio

  Copyright (C) 2004-2026 hzdr.de and contributors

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

//! @file CHDF5File.cpp
//! @brief contains the implementation of the class CHDF5File

#include "CHDF5File.h"
#include "CHDF5FrameHeader.h"
#include "CHDF5MainHeader.h"
#include "CMedIOHeaderDictionary.h"
#include "CMedIOHeaderMapping.h"
#include "MedIOFileMode.h"
#include "MedIOLimits.h"
#include "config.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QMutex>
#include <QMutexLocker>
#include <QSet>
#include <QStringList>
#include <QVector>

#include <cmath>
#include <limits>

#include <rtdebug.h>

#ifdef MEDIO_HAVE_HDF5
#include <hdf5.h>
#endif

namespace {

// the signature of an HDF5 file (format specification: "\211HDF\r\n\032\n")
const char signature[] = { '\x89', 'H', 'D', 'F', '\r', '\n', '\x1a', '\n' };
const qint64 signatureSize = sizeof(signature);

// the signature is at the start of the file or, after a user block, at offset
// 512, 1024, 2048, ... (the size of a user block is a power of two from 512)
const qint64 firstUserBlockSize = 512;

// the layout read and written (docs/hdf5.md)
const char* const layoutName = "MEDIO-IMAGE";
const int layoutMajorVersion = 1;
const char* const layoutVersion = "1.0";

// the layout of ITK (itk::HDF5ImageIO): the first image of the file, and the entry of its
// metadata with the attributes of libmedio as JSON object (docs/hdf5.md)
const char* const itkImage = "ITKImage/0";
const char* const itkJsonEntry = "MEDIO_JSON";

// MINC 2: the image in full resolution and the section of the attributes with the native
// fields of the file
const char* const mincRoot = "minc-2.0";
const char* const mincImage = "minc-2.0/image/0/image";
const char* const mincSection = "MINC";
// the variable of /minc-2.0/info libmedio writes its attributes into, as JSON object in
// the attribute json (docs/hdf5.md)
const char* const mincJsonVariable = "medio";

#ifdef MEDIO_HAVE_HDF5

// a chunk of the voxels holds whole planes of one volume with at most this much data
const qint64 maxChunkBytes = 1 << 20;
const unsigned deflateLevel = 4;

// the datasets of /image/volumes with a value of the frame attributes and their units
struct FrameDataset { const char* name; const char* units; };
const FrameDataset frameDatasets[] = { { "FrameReferenceTime", "ms" }, { "DecayFactor", "1" }, { "DeadTimeFactor", "1" },
                                       { "TriggerTime", "ms" }, { "TablePosition", "mm" } };
const int frameDatasetCount = sizeof(frameDatasets) / sizeof(frameDatasets[0]);

// the defined terms of DICOM Units (0054,1001) in UCUM notation as DICOM PS3.3 C.8.9.1.1.3
// gives them (with the symbol L of the litre, as the other formats of libmedio write it),
// STDDEV, for which DICOM gives none, and KBQCC of libmedio; NULL for other terms
// (docs/hdf5.md)
const char* ucumOfUnits(const QString& units)
{
  static const char* const table[][2] = {
    { "CNTS", "{counts}" }, { "NONE", "1" }, { "CM2", "cm2" }, { "CM2ML", "cm2/mL" }, { "PCNT", "%" },
    { "CPS", "{counts}/s" }, { "BQML", "Bq/mL" }, { "MGMINML", "mg/min/mL" }, { "UMOLMINML", "umol/min/mL" },
    { "MLMING", "mL/min/g" }, { "MLG", "mL/g" }, { "1CM", "/cm" }, { "UMOLML", "umol/mL" },
    { "PROPCNTS", "{propcounts}" }, { "PROPCPS", "{propcounts}/s" }, { "MLMINML", "mL/min/mL" },
    { "MLML", "mL/mL" }, { "GML", "g/mL" }, { "STDDEV", "{stddev}" }, { "KBQCC", "kBq/mL" } };
  for(unsigned i = 0; i < sizeof(table) / sizeof(table[0]); i++)
  {
    if(units == QLatin1String(table[i][0]))
      return table[i][1];
  }
  return NULL;
}

// largest number of values of an attribute or of a dataset with one value per volume
const qint64 maxValues = 32767;

// the HDF5 library is used by one thread at a time
Q_GLOBAL_STATIC(QMutex, hdf5Mutex)

// holds the lock of the HDF5 library and keeps it from printing its error stack
// (failing calls are expected when a file is examined); the error handler of the
// application is restored afterwards
class HDF5Lock
{
  public:
    HDF5Lock() : m_locker(hdf5Mutex()), m_function(NULL), m_data(NULL)
    {
      H5Eget_auto2(H5E_DEFAULT, &m_function, &m_data);
      H5Eset_auto2(H5E_DEFAULT, NULL, NULL);
    }
    ~HDF5Lock()
    {
      H5Eset_auto2(H5E_DEFAULT, m_function, m_data);
    }

  private:
    HDF5Lock(const HDF5Lock&);
    HDF5Lock& operator=(const HDF5Lock&);

    QMutexLocker m_locker;
    H5E_auto2_t m_function;
    void* m_data;
};

// an identifier of the HDF5 library, closed with the object
class HDF5Id
{
  public:
    enum Kind { File, Group, Dataset, Space, Type, Attribute };

    HDF5Id(Kind kind, hid_t id) : m_kind(kind), m_id(id) { }
    ~HDF5Id() { close(); }

    operator hid_t() const { return m_id; }
    bool isValid() const { return m_id >= 0; }

    void close()
    {
      if(m_id < 0)
        return;
      switch(m_kind)
      {
        case File:      H5Fclose(m_id); break;
        case Group:     H5Gclose(m_id); break;
        case Dataset:   H5Dclose(m_id); break;
        case Space:     H5Sclose(m_id); break;
        case Type:      H5Tclose(m_id); break;
        case Attribute: H5Aclose(m_id); break;
      }
      m_id = -1;
    }

  private:
    HDF5Id(const HDF5Id&);
    HDF5Id& operator=(const HDF5Id&);

    Kind m_kind;
    hid_t m_id;
};

// true if every group of the path and the object itself exist
bool exists(hid_t location, const QByteArray& path)
{
  QByteArray partial;
  foreach(const QByteArray& name, path.split('/'))
  {
    partial += (partial.isEmpty() ? "" : "/") + name;
    if(H5Lexists(location, partial.constData(), H5P_DEFAULT) <= 0)
      return false;
  }
  return true;
}

// number of values of a dataspace: 1 for a scalar, the size of one dimension,
// -1 for other dataspaces; scalar is set accordingly
qint64 valueCount(hid_t space, bool& scalar)
{
  scalar = false;
  const H5S_class_t type = H5Sget_simple_extent_type(space);
  if(type == H5S_SCALAR)
  {
    scalar = true;
    return 1;
  }
  if(type != H5S_SIMPLE || H5Sget_simple_extent_ndims(space) != 1)
    return -1;

  hsize_t size = 0;
  if(H5Sget_simple_extent_dims(space, &size, NULL) != 1 || size > static_cast<hsize_t>(maxValues))
    return -1;
  return static_cast<qint64>(size);
}

void reclaim(hid_t type, hid_t space, void* buffer)
{
#if H5_VERSION_GE(1, 12, 0)
  H5Treclaim(type, space, H5P_DEFAULT, buffer);
#else
  H5Dvlen_reclaim(type, space, H5P_DEFAULT, buffer);
#endif
}

// the strings of an attribute or dataset (read: H5Aread or H5Dread), variable or
// fixed length, UTF-8 or ASCII
template<typename Read>
bool readStrings(hid_t fileType, hid_t space, qint64 count, Read read, QStringList& strings)
{
  HDF5Id memoryType(HDF5Id::Type, H5Tcopy(H5T_C_S1));
  if(memoryType.isValid() == false || H5Tset_cset(memoryType, H5Tget_cset(fileType)) < 0)
    return false;

  if(H5Tis_variable_str(fileType) > 0)
  {
    if(H5Tset_size(memoryType, H5T_VARIABLE) < 0)
      return false;
    QVector<char*> buffer(static_cast<int>(count), NULL);
    if(read(memoryType, buffer.data()) < 0)
      return false;
    for(int i = 0; i < buffer.size(); i++)
      strings.append(QString::fromUtf8(buffer[i]));
    reclaim(memoryType, space, buffer.data());
    return true;
  }

  // fixed length: with room for the terminating zero of strings padded otherwise
  const size_t size = H5Tget_size(fileType);
  if(size == 0 || size > static_cast<size_t>(MedIOLimits::MaxByteArraySize) / static_cast<size_t>(count) - 1 ||
     H5Tset_size(memoryType, size + 1) < 0 || H5Tset_strpad(memoryType, H5T_STR_NULLTERM) < 0)
    return false;
  QByteArray buffer(static_cast<int>(count * (size + 1)), '\0');
  if(read(memoryType, buffer.data()) < 0)
    return false;
  for(qint64 i = 0; i < count; i++)
  {
    const char* text = buffer.constData() + i * (size + 1);
    strings.append(QString::fromUtf8(text, static_cast<int>(qstrnlen(text, static_cast<uint>(size)))));
  }
  return true;
}

struct ReadAttribute
{
  hid_t id;
  herr_t operator()(hid_t type, void* buffer) const { return H5Aread(id, type, buffer); }
};

struct ReadDataset
{
  hid_t id;
  herr_t operator()(hid_t type, void* buffer) const { return H5Dread(id, type, H5S_ALL, H5S_ALL, H5P_DEFAULT, buffer); }
};

// value of an attribute: a string or number for a scalar, an array for one
// dimension, Undefined for anything else
QJsonValue attributeValue(hid_t object, const char* name)
{
  HDF5Id attribute(HDF5Id::Attribute, H5Aopen(object, name, H5P_DEFAULT));
  if(attribute.isValid() == false)
    return QJsonValue(QJsonValue::Undefined);
  HDF5Id type(HDF5Id::Type, H5Aget_type(attribute));
  HDF5Id space(HDF5Id::Space, H5Aget_space(attribute));
  bool scalar = false;
  const qint64 count = (type.isValid() && space.isValid()) ? valueCount(space, scalar) : -1;
  if(count < 0)
    return QJsonValue(QJsonValue::Undefined);

  QJsonArray values;
  const H5T_class_t typeClass = H5Tget_class(type);
  if(typeClass == H5T_STRING)
  {
    QStringList strings;
    const ReadAttribute read = { attribute };
    if(count > 0 && readStrings(type, space, count, read, strings) == false)
      return QJsonValue(QJsonValue::Undefined);
    foreach(const QString& string, strings)
      values.append(string);
  }
  else if(typeClass == H5T_INTEGER || typeClass == H5T_FLOAT)
  {
    QVector<double> numbers(static_cast<int>(count));
    if(count > 0 && H5Aread(attribute, H5T_NATIVE_DOUBLE, numbers.data()) < 0)
      return QJsonValue(QJsonValue::Undefined);
    foreach(double number, numbers)
    {
      if(std::isfinite(number) == false)   // no JSON value
        return QJsonValue(QJsonValue::Undefined);
      values.append(number);
    }
  }
  else
    return QJsonValue(QJsonValue::Undefined);

  if(scalar)
    return values.at(0);
  return values;
}

// string of a scalar string attribute (false if there is none)
bool stringAttribute(hid_t object, const char* name, QString& string)
{
  if(H5Aexists(object, name) <= 0)
    return false;
  const QJsonValue value = attributeValue(object, name);
  if(value.isString() == false)
    return false;
  string = value.toString();
  return true;
}

herr_t collectName(hid_t, const char* name, const H5A_info_t*, void* data)
{
  static_cast<QList<QByteArray>*>(data)->append(QByteArray(name));
  return 0;
}

// names of the attributes of an object
QList<QByteArray> attributeNames(hid_t object)
{
  QList<QByteArray> names;
  hsize_t index = 0;
  H5Aiterate2(object, H5_INDEX_NAME, H5_ITER_INC, &index, collectName, &names);
  return names;
}

// the values of a dataset of numbers with the given dimensions
bool readNumbers(hid_t file, const char* path, const QVector<hsize_t>& dimensions, QVector<double>& numbers)
{
  HDF5Id dataset(HDF5Id::Dataset, H5Dopen2(file, path, H5P_DEFAULT));
  if(dataset.isValid() == false)
    return false;
  HDF5Id type(HDF5Id::Type, H5Dget_type(dataset));
  HDF5Id space(HDF5Id::Space, H5Dget_space(dataset));
  if(type.isValid() == false || space.isValid() == false)
    return false;
  const H5T_class_t typeClass = H5Tget_class(type);
  if(typeClass != H5T_INTEGER && typeClass != H5T_FLOAT)
    return false;

  QVector<hsize_t> size(dimensions.size());
  if(H5Sget_simple_extent_type(space) != H5S_SIMPLE || H5Sget_simple_extent_ndims(space) != dimensions.size() ||
     H5Sget_simple_extent_dims(space, size.data(), NULL) != dimensions.size() || size != dimensions)
    return false;

  qint64 count = 1;
  foreach(hsize_t n, dimensions)
    count *= static_cast<qint64>(n);
  numbers.resize(static_cast<int>(count));
  return H5Dread(dataset, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, numbers.data()) >= 0;
}

bool allFinite(const QVector<double>& numbers)
{
  foreach(double number, numbers)
  {
    if(std::isfinite(number) == false)
      return false;
  }
  return true;
}

//---------------------------------------------------------------------------------------------
// writing

// a variable-length UTF-8 string type
hid_t createTextType()
{
  const hid_t type = H5Tcopy(H5T_C_S1);
  if(type >= 0 && (H5Tset_size(type, H5T_VARIABLE) < 0 || H5Tset_cset(type, H5T_CSET_UTF8) < 0))
  {
    H5Tclose(type);
    return -1;
  }
  return type;
}

// a string attribute (scalar) or an attribute with one dimension of strings
bool writeTextAttribute(hid_t object, const char* name, const QStringList& strings, bool scalar)
{
  QList<QByteArray> utf8;
  QVector<const char*> pointers;
  foreach(const QString& string, strings)
    utf8.append(string.toUtf8());
  for(int i = 0; i < utf8.size(); i++)
    pointers.append(utf8[i].constData());

  const hsize_t count = static_cast<hsize_t>(pointers.size());
  HDF5Id type(HDF5Id::Type, createTextType());
  HDF5Id space(HDF5Id::Space, scalar ? H5Screate(H5S_SCALAR) : H5Screate_simple(1, &count, NULL));
  if(type.isValid() == false || space.isValid() == false || count == 0)
    return false;
  HDF5Id attribute(HDF5Id::Attribute, H5Acreate2(object, name, type, space, H5P_DEFAULT, H5P_DEFAULT));
  return attribute.isValid() && H5Awrite(attribute, type, pointers.constData()) >= 0;
}

bool writeTextAttribute(hid_t object, const char* name, const QString& string)
{
  return writeTextAttribute(object, name, QStringList() << string, true);
}

// a scalar number attribute: little-endian float64, or int32 for whole numbers of integer attributes
bool writeNumberAttribute(hid_t object, const char* name, double number, bool integer)
{
  const bool int32 = integer && number == std::floor(number) &&
                     number >= static_cast<double>(std::numeric_limits<qint32>::min()) &&
                     number <= static_cast<double>(std::numeric_limits<qint32>::max());
  HDF5Id space(HDF5Id::Space, H5Screate(H5S_SCALAR));
  if(space.isValid() == false)
    return false;
  HDF5Id attribute(HDF5Id::Attribute, H5Acreate2(object, name, int32 ? H5T_STD_I32LE : H5T_IEEE_F64LE, space,
                                                 H5P_DEFAULT, H5P_DEFAULT));
  return attribute.isValid() && H5Awrite(attribute, H5T_NATIVE_DOUBLE, &number) >= 0;
}

// a dataset of numbers with the given dimensions and, if given, the attribute units
bool writeNumbers(hid_t location, const char* name, hid_t fileType, const QVector<hsize_t>& dimensions,
                  const QVector<double>& numbers, const char* units)
{
  HDF5Id space(HDF5Id::Space, H5Screate_simple(dimensions.size(), dimensions.constData(), NULL));
  if(space.isValid() == false)
    return false;
  HDF5Id dataset(HDF5Id::Dataset, H5Dcreate2(location, name, fileType, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT));
  return dataset.isValid() &&
         H5Dwrite(dataset, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, numbers.constData()) >= 0 &&
         (units == NULL || writeTextAttribute(dataset, "units", QString::fromLatin1(units)));
}

// true if the two affines (12 values) give the same position of the voxels, as
// CMedIOVolume::hasSameGeometry() compares them
// the numbers of a dataset with one dimension of at most max values (ITK: Dimension,
// Origin, Spacing, whose length is the number of dimensions of the image)
bool readVector(hid_t location, const char* name, int max, QVector<double>& numbers)
{
  HDF5Id dataset(HDF5Id::Dataset, H5Dopen2(location, name, H5P_DEFAULT));
  HDF5Id space(HDF5Id::Space, dataset.isValid() ? H5Dget_space(dataset) : -1);
  hsize_t size = 0;
  if(space.isValid() == false || H5Sget_simple_extent_type(space) != H5S_SIMPLE ||
     H5Sget_simple_extent_ndims(space) != 1 || H5Sget_simple_extent_dims(space, &size, NULL) != 1 ||
     size < 1 || size > static_cast<hsize_t>(max))
    return false;
  return readNumbers(location, name, QVector<hsize_t>() << size, numbers) && allFinite(numbers);
}

// value of a dataset of strings or numbers: the value itself for a scalar and for one
// element (as ITK stores the entries of its metadata), an array for more elements of
// one dimension, Undefined for anything else
QJsonValue datasetValue(hid_t location, const char* name)
{
  HDF5Id dataset(HDF5Id::Dataset, H5Dopen2(location, name, H5P_DEFAULT));
  HDF5Id type(HDF5Id::Type, dataset.isValid() ? H5Dget_type(dataset) : -1);
  HDF5Id space(HDF5Id::Space, dataset.isValid() ? H5Dget_space(dataset) : -1);
  bool scalar = false;
  const qint64 count = (type.isValid() && space.isValid()) ? valueCount(space, scalar) : -1;
  if(count < 1)
    return QJsonValue(QJsonValue::Undefined);

  QJsonArray values;
  const H5T_class_t typeClass = H5Tget_class(type);
  if(typeClass == H5T_STRING)
  {
    QStringList strings;
    const ReadDataset read = { dataset };
    if(readStrings(type, space, count, read, strings) == false)
      return QJsonValue(QJsonValue::Undefined);
    foreach(const QString& string, strings)
      values.append(string);
  }
  else if(typeClass == H5T_INTEGER || typeClass == H5T_FLOAT)
  {
    QVector<double> numbers(static_cast<int>(count));
    if(H5Dread(dataset, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, numbers.data()) < 0 || allFinite(numbers) == false)
      return QJsonValue(QJsonValue::Undefined);
    foreach(double number, numbers)
      values.append(number);
  }
  else
    return QJsonValue(QJsonValue::Undefined);

  if(count == 1)
    return values.at(0);
  return values;
}

// names of the objects of a group
QList<QByteArray> linkNames(hid_t group)
{
  QList<QByteArray> names;
  H5G_info_t info;
  if(H5Gget_info(group, &info) < 0)
    return names;
  for(hsize_t i = 0; i < info.nlinks; i++)
  {
    const ssize_t length = H5Lget_name_by_idx(group, ".", H5_INDEX_NAME, H5_ITER_INC, i, NULL, 0, H5P_DEFAULT);
    if(length < 0 || length > 4096)
      continue;
    QByteArray name(static_cast<int>(length) + 1, '\0');
    if(H5Lget_name_by_idx(group, ".", H5_INDEX_NAME, H5_ITER_INC, i, name.data(), static_cast<size_t>(name.size()),
                          H5P_DEFAULT) >= 0)
      names.append(QByteArray(name.constData()));
  }
  return names;
}

bool sameAffine(const double* a, const double* b)
{
  for(int i = 0; i < 12; i++)
  {
    if(std::fabs(a[i] - b[i]) > 1e-3 + 1e-6 * std::fabs(a[i]))
      return false;
  }
  return true;
}

#endif // MEDIO_HAVE_HDF5

} // namespace

class CHDF5FilePrivate
{
  public:
    CHDF5FilePrivate() : newLayout(CHDF5File::MedioImage), newLayoutGiven(false) { clear(); }

    //! the layout of a new file of this name: the one given, or that of its extension
    CHDF5File::Layout layoutOfNewFile(const QString& fileName) const
    {
      if(newLayoutGiven == false && fileName.endsWith(".mnc", Qt::CaseInsensitive))
        return CHDF5File::MINC2Image;
      return newLayout;
    }

    void clear()
    {
#ifdef MEDIO_HAVE_HDF5
      file = -1;
      dataset = -1;
#endif
      layout = CHDF5File::NoLayout;
      dataRank = 4;
      version.clear();
      for(int i = 0; i < 3; i++)
        dimensions[i] = 0;
      dataType = CMedIOVolume::UnknownDataType;
      units.clear();
      affines.clear();
      frames.clear();
      gates.clear();
      beds.clear();
      starts.clear();
      durations.clear();
      frameValues.clear();
      mainAttributes = QJsonObject();
      frameObjects = QJsonArray();
      firstGate.clear();
      writing = false;
      headerWritten = false;
      failed = false;
      aborted = false;
      temporaryName.clear();
      frameDefaults = QJsonArray();
      pending.clear();
      mincInteger = false;
      mincValid[0] = mincValid[1] = 0.0;
      mincScaleDimensions = 0;
      mincMinimum.clear();
      mincMaximum.clear();
      writtenMinimum.clear();
      writtenMaximum.clear();
    }

    int volumes() const { return frames.size(); }

#ifdef MEDIO_HAVE_HDF5
    bool read(QString& reason);
    bool readHeader(QString& reason);
    bool readItk(QString& reason);
    void readItkMetaData(hid_t image);
    bool readMinc(QString& reason);
    void readMincInfo();
    bool readMincVolume(int volume, char* values);
    bool create(const QString& fileName, QString& reason);
    bool createDataset(int rank);
    bool writeImageVolume(int volume, const QByteArray& data);
    bool writeItk();
    bool writeMinc();
    bool writeMincInfo(hid_t info);
    bool writeVolume(int volume, const QByteArray& data);
    bool writeTables();
    bool writeHeader();

    hid_t file;                          //!< the open file, -1 if none
    hid_t dataset;                       //!< /image/data
#endif

    QString error;                       //!< the reason why open() failed
    CHDF5File::Layout layout;            //!< the layout of the open file
    int dataRank;                        //!< dimensions of the dataset of the voxels: 4, ITK and MINC 2 images of one volume: 3
    QString version;                     //!< FormatVersion, ITK: the version of ITK that wrote the file
    int dimensions[3];                   //!< nx, ny, nz
    CMedIOVolume::DataType dataType;     //!< Float32 or Float64
    QString units;                       //!< DICOM Units of the values
    QVector<double> affines;             //!< 12 values per volume
    QVector<int> frames, gates, beds;    //!< index of the volumes
    QVector<double> starts, durations;   //!< frame timing (s)
    QMap<QString, QVector<double> > frameValues;   //!< further datasets of /image/volumes
    QJsonObject mainAttributes;          //!< attributes of the main header
    QJsonArray frameObjects;             //!< "Frames" of the JSON object, one entry per volume or empty
    QList<int> firstGate;                //!< volumes of the first gate and bed position

    // a new file
    bool writing;                        //!< opened for writing
    bool headerWritten;                  //!< the main header (mainAttributes) was given
    bool failed;                         //!< writing failed: the file is discarded
    bool aborted;                        //!< ... because it was aborted (CHDF5File::abort()): no error is reported
    QString temporaryName;               //!< the name the file is written under
    QJsonArray frameDefaults;            //!< "Frames" of the main header written
    QByteArray pending;                  //!< ITK, MINC 2: the first volume, until a second one makes the image one of four dimensions
    QVector<double> writtenMinimum, writtenMaximum;   //!< MINC 2: the range of the finite values of the volumes written

    // MINC 2: integers are stored values that are scaled when they are read
    bool mincInteger;                    //!< the voxels are integers
    double mincValid[2];                 //!< valid range of the stored values
    int mincScaleDimensions;             //!< leading dimensions of the image the real ranges are given for (0..2)
    QVector<double> mincMinimum, mincMaximum;   //!< real range of every part of the image (image-min, image-max)

    // kept when the file is closed
    CHDF5File::Layout newLayout;         //!< the layout of the next file opened for writing
    bool newLayoutGiven;                 //!< set with setNewFileLayout(); otherwise the file name decides
};

#ifdef MEDIO_HAVE_HDF5

// read the description of the image of an open file (the lock is held)
bool CHDF5FilePrivate::read(QString& reason)
{
  // an image of ITK or a MINC 2 file
  if(H5Aexists(file, "Format") <= 0 && exists(file, itkImage))
    return readItk(reason);
  if(H5Aexists(file, "Format") <= 0 && exists(file, mincRoot))
    return readMinc(reason);

  // the layout and its version
  layout = CHDF5File::MedioImage;
  dataRank = 4;
  QString format;
  if(stringAttribute(file, "Format", format) == false || format != QLatin1String(layoutName))
  {
    reason = QString("the HDF5 file has another layout than %1 (see docs/hdf5.md)").arg(layoutName);
    return false;
  }
  bool majorOk = false, minorOk = false;
  const bool hasVersion = stringAttribute(file, "FormatVersion", version);
  const QStringList parts = version.split('.');
  const int major = parts.value(0).toInt(&majorOk);
  parts.value(1).toInt(&minorOk);
  if(hasVersion == false || parts.size() != 2 || majorOk == false || minorOk == false)
  {
    reason = QString("invalid FormatVersion '%1'").arg(version);
    return false;
  }
  if(major != layoutMajorVersion)
  {
    reason = QString("version %1 of the layout %2 is not supported").arg(version, layoutName);
    return false;
  }

  // the voxels
  if(exists(file, "image/data") == false || (dataset = H5Dopen2(file, "image/data", H5P_DEFAULT)) < 0)
  {
    reason = "the dataset /image/data is missing";
    return false;
  }
  HDF5Id type(HDF5Id::Type, H5Dget_type(dataset));
  HDF5Id space(HDF5Id::Space, H5Dget_space(dataset));
  hsize_t size[4] = { 0, 0, 0, 0 };
  if(type.isValid() == false || space.isValid() == false || H5Sget_simple_extent_type(space) != H5S_SIMPLE ||
     H5Sget_simple_extent_ndims(space) != 4 || H5Sget_simple_extent_dims(space, size, NULL) != 4)
  {
    reason = "/image/data is no dataset with the dimensions [volume][z][y][x]";
    return false;
  }
  if(H5Tget_class(type) == H5T_FLOAT && H5Tget_size(type) == 4)
    dataType = CMedIOVolume::Float32;
  else if(H5Tget_class(type) == H5T_FLOAT && H5Tget_size(type) == 8)
    dataType = CMedIOVolume::Float64;
  else
  {
    reason = "the values of /image/data are neither float32 nor float64";
    return false;
  }
  const hsize_t limit = static_cast<hsize_t>(std::numeric_limits<short>::max());
  if(size[0] < 1 || size[0] > limit || size[1] < 1 || size[1] > limit || size[2] < 1 || size[2] > limit ||
     size[3] < 1 || size[3] > limit ||
     MedIOLimits::fitsByteArray(static_cast<qint64>(size[1] * size[2] * size[3]) *
                                CMedIOVolume::bytesPerVoxel(dataType)) == false)
  {
    reason = "the dimensions of /image/data are not supported";
    return false;
  }
  const int count = static_cast<int>(size[0]);
  dimensions[0] = static_cast<int>(size[3]);
  dimensions[1] = static_cast<int>(size[2]);
  dimensions[2] = static_cast<int>(size[1]);

  // the unit of the values: both attributes or none
  const bool hasUnits = stringAttribute(dataset, "Units", units);
  if(hasUnits != (H5Aexists(dataset, "units") > 0))
  {
    reason = "/image/data has only one of the attributes Units and units";
    return false;
  }

  // the position of the voxels
  QVector<double> affine;
  if(exists(file, "image/affine") == false ||
     readNumbers(file, "image/affine", QVector<hsize_t>() << 3 << 4, affine) == false || allFinite(affine) == false)
  {
    reason = "/image/affine is missing or no dataset of 3 x 4 numbers";
    return false;
  }
  if(exists(file, "image/volumes/affine"))
  {
    if(readNumbers(file, "image/volumes/affine", QVector<hsize_t>() << static_cast<hsize_t>(count) << 3 << 4, affines) == false ||
       allFinite(affines) == false)
    {
      reason = "/image/volumes/affine is no dataset of 3 x 4 numbers per volume";
      return false;
    }
  }
  else
  {
    for(int i = 0; i < count; i++)
      affines += affine;
  }

  // one row per volume
  const QVector<hsize_t> perVolume = QVector<hsize_t>() << static_cast<hsize_t>(count);
  static const char* const required[] = { "Frame", "FrameTimesStart", "FrameDuration" };
  QVector<double> values[3];
  for(int i = 0; i < 3; i++)
  {
    const QByteArray path = QByteArray("image/volumes/") + required[i];
    if(exists(file, path) == false || readNumbers(file, path.constData(), perVolume, values[i]) == false ||
       allFinite(values[i]) == false)
    {
      reason = QString("/%1 is missing or has not one number per volume").arg(QString::fromLatin1(path));
      return false;
    }
  }
  starts = values[1];
  durations = values[2];

  static const char* const indexNames[] = { "Frame", "Gate", "Bed" };
  QVector<int>* const indices[] = { &frames, &gates, &beds };
  for(int i = 0; i < 3; i++)
  {
    QVector<double> numbers = values[0];
    const QByteArray path = QByteArray("image/volumes/") + indexNames[i];
    if(i > 0)
    {
      numbers = QVector<double>(count, i == 1 ? 1.0 : 0.0);   // one gate, one bed position
      if(exists(file, path) && readNumbers(file, path.constData(), perVolume, numbers) == false)
      {
        reason = QString("/%1 has not one number per volume").arg(QString::fromLatin1(path));
        return false;
      }
    }
    foreach(double number, numbers)
    {
      // frames and gates start with 1, bed positions with 0
      if(number != std::floor(number) || number < (i == 2 ? 0.0 : 1.0) || number > static_cast<double>(limit))
      {
        reason = QString("/%1 has invalid values").arg(QString::fromLatin1(path));
        return false;
      }
      indices[i]->append(static_cast<int>(number));
    }
  }

  // every volume has its own frame, gate and bed position
  QSet<QString> seen;
  int firstGateNumber = gates[0], firstBedNumber = beds[0];
  for(int i = 0; i < count; i++)
  {
    const QString key = QString("%1/%2/%3").arg(frames[i]).arg(gates[i]).arg(beds[i]);
    if(seen.contains(key) || durations[i] < 0.0)
    {
      reason = seen.contains(key) ? "several volumes have the same frame, gate and bed position"
                                  : "/image/volumes/FrameDuration has negative values";
      return false;
    }
    seen.insert(key);
    firstGateNumber = qMin(firstGateNumber, gates[i]);
    firstBedNumber = qMin(firstBedNumber, beds[i]);
  }
  for(int i = 0; i < count; i++)
  {
    if(gates[i] == firstGateNumber && beds[i] == firstBedNumber)
      firstGate.append(i);
  }

  // further values of the volumes
  for(int i = 0; i < frameDatasetCount; i++)
  {
    const QByteArray path = QByteArray("image/volumes/") + frameDatasets[i].name;
    if(exists(file, path) == false)
      continue;
    QVector<double> numbers;
    if(readNumbers(file, path.constData(), perVolume, numbers) == false || allFinite(numbers) == false)
    {
      reason = QString("/%1 has not one number per volume").arg(QString::fromLatin1(path));
      return false;
    }
    frameValues[QString::fromLatin1(frameDatasets[i].name)] = numbers;
  }

  return readHeader(reason);
}

// the attributes of the study: the JSON object of the file and the typed
// attributes, which are the valid ones if both give a value
bool CHDF5FilePrivate::readHeader(QString& reason)
{
  if(exists(file, "header") == false)
  {
    if(units.isEmpty() == false)
      mainAttributes["Units"] = units;
    return true;
  }
  HDF5Id header(HDF5Id::Group, H5Gopen2(file, "header", H5P_DEFAULT));
  if(header.isValid() == false)
  {
    reason = "/header is no group";
    return false;
  }

  if(exists(header, "json"))
  {
    HDF5Id json(HDF5Id::Dataset, H5Dopen2(header, "json", H5P_DEFAULT));
    HDF5Id type(HDF5Id::Type, json.isValid() ? H5Dget_type(json) : -1);
    HDF5Id space(HDF5Id::Space, json.isValid() ? H5Dget_space(json) : -1);
    QStringList strings;
    const ReadDataset read = { json };
    QJsonParseError error;
    QJsonDocument document;
    if(type.isValid() && space.isValid() && H5Tget_class(type) == H5T_STRING &&
       H5Sget_simple_extent_type(space) == H5S_SCALAR && readStrings(type, space, 1, read, strings))
      document = QJsonDocument::fromJson(strings.value(0).toUtf8(), &error);
    if(document.isObject() == false)
    {
      reason = "/header/json is no JSON object";
      return false;
    }
    mainAttributes = document.object();

    // the frame attributes of all volumes
    const QJsonArray objects = mainAttributes.take(QString::fromLatin1(CMedIOHeaderDictionary::FramesKey)).toArray();
    if(objects.size() == volumes())
      frameObjects = objects;
  }

  foreach(const QByteArray& name, attributeNames(header))
  {
    const QJsonValue value = attributeValue(header, name.constData());
    if(value.isUndefined() == false)
      mainAttributes[QString::fromUtf8(name)] = value;
  }

  // code sequences: groups with the strings of the code
  foreach(const CMedIOHeaderDictionary::Entry* entry, CMedIOHeaderDictionary::entries())
  {
    if(entry->type != CMedIOHeaderDictionary::Code || exists(header, entry->keyword) == false)
      continue;
    HDF5Id group(HDF5Id::Group, H5Gopen2(header, entry->keyword, H5P_DEFAULT));
    if(group.isValid() == false)
      continue;
    QJsonObject code;
    foreach(const QByteArray& name, attributeNames(group))
    {
      const QJsonValue value = attributeValue(group, name.constData());
      if(value.isString())
        code[QString::fromUtf8(name)] = value;
    }
    mainAttributes[QString::fromLatin1(entry->keyword)] = code;
  }

  // the unit given with the values is the valid one
  if(units.isEmpty() == false)
    mainAttributes["Units"] = units;

  return true;
}

// read the description of an image of ITK (group /ITKImage/0, as itk::HDF5ImageIO writes
// it): the voxels [t][z][y][x] of an image with the dimensions x, y, z[, t], the origin,
// the spacing and the direction of every axis in LPS coordinates (the lock is held)
bool CHDF5FilePrivate::readItk(QString& reason)
{
  layout = CHDF5File::ITKImage;

  HDF5Id image(HDF5Id::Group, H5Gopen2(file, itkImage, H5P_DEFAULT));
  if(image.isValid() == false)
  {
    reason = "/ITKImage/0 is no group";
    return false;
  }

  // the voxels
  if(exists(image, "VoxelData") == false || (dataset = H5Dopen2(image, "VoxelData", H5P_DEFAULT)) < 0)
  {
    reason = "the dataset /ITKImage/0/VoxelData is missing";
    return false;
  }
  HDF5Id type(HDF5Id::Type, H5Dget_type(dataset));
  HDF5Id space(HDF5Id::Space, H5Dget_space(dataset));
  hsize_t size[4] = { 0, 0, 0, 0 };
  const int rank = (space.isValid() && H5Sget_simple_extent_type(space) == H5S_SIMPLE) ? H5Sget_simple_extent_ndims(space) : -1;
  QVector<double> dimension;
  if(type.isValid() == false || rank < 1 || exists(image, "Dimension") == false ||
     readVector(image, "Dimension", 16, dimension) == false)
  {
    reason = "/ITKImage/0 has no dataset VoxelData with the dimensions given by the dataset Dimension";
    return false;
  }
  const int n = dimension.size();
  if(rank == n + 1)
  {
    reason = "the ITK image has several components per voxel (vector images are not supported)";
    return false;
  }
  if(rank != n || n < 3 || n > 4 || H5Sget_simple_extent_dims(space, size, NULL) != rank)
  {
    reason = QString("the ITK image has %1 dimensions (images with 3 or 4 dimensions are supported)").arg(n);
    return false;
  }
  for(int i = 0; i < n; i++)
  {
    // VoxelData has the dimensions in reversed order
    if(dimension[i] != static_cast<double>(size[n - 1 - i]))
    {
      reason = "/ITKImage/0/Dimension does not give the dimensions of VoxelData";
      return false;
    }
  }

  // The values are converted when they are read: integers of up to 16 bits and float32
  // into float32, wider integers and float64 into float64, which holds integers of 32
  // bits exactly.
  const H5T_class_t typeClass = H5Tget_class(type);
  if(typeClass != H5T_INTEGER && typeClass != H5T_FLOAT)
  {
    reason = "the values of /ITKImage/0/VoxelData are no numbers";
    return false;
  }
  dataType = (H5Tget_size(type) <= 2 || (typeClass == H5T_FLOAT && H5Tget_size(type) == 4)) ? CMedIOVolume::Float32
                                                                                            : CMedIOVolume::Float64;
  const hsize_t limit = static_cast<hsize_t>(std::numeric_limits<short>::max());
  bool supported = true;
  for(int i = 0; i < n; i++)
    supported = supported && size[i] >= 1 && size[i] <= limit;
  if(supported == false ||
     MedIOLimits::fitsByteArray(static_cast<qint64>(dimension[0] * dimension[1] * dimension[2]) *
                                CMedIOVolume::bytesPerVoxel(dataType)) == false)
  {
    reason = "the dimensions of /ITKImage/0/VoxelData are not supported";
    return false;
  }
  dataRank = n;
  const int count = (n == 4) ? static_cast<int>(dimension[3]) : 1;
  for(int i = 0; i < 3; i++)
    dimensions[i] = static_cast<int>(dimension[i]);

  // the position of the voxels: voxel index i of axis a is spacing[a] x i along the
  // direction of the axis from the origin, in LPS coordinates (mm) as in libmedio
  QVector<double> origin, spacing, directions;
  if(exists(image, "Origin") == false || readVector(image, "Origin", n, origin) == false || origin.size() != n ||
     exists(image, "Spacing") == false || readVector(image, "Spacing", n, spacing) == false || spacing.size() != n ||
     exists(image, "Directions") == false ||
     readNumbers(image, "Directions", QVector<hsize_t>() << static_cast<hsize_t>(n) << static_cast<hsize_t>(n), directions) == false ||
     allFinite(directions) == false)
  {
    reason = QString("/ITKImage/0 has no datasets Origin and Spacing of %1 numbers and Directions of %1 x %1 numbers").arg(n);
    return false;
  }
  double m[3][4];
  for(int row = 0; row < 3; row++)
  {
    for(int axis = 0; axis < 3; axis++)
      m[row][axis] = directions[axis * n + row] * spacing[axis];
    m[row][3] = origin[row];
  }
  const double determinant = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
                             m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                             m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
  // (the axes are no directions of their own if the volume they span is nothing
  // compared with the product of their lengths)
  double lengths = 1.0;
  for(int axis = 0; axis < 3; axis++)
    lengths *= std::sqrt(m[0][axis] * m[0][axis] + m[1][axis] * m[1][axis] + m[2][axis] * m[2][axis]);
  if(std::isfinite(determinant) == false || std::isfinite(lengths) == false || std::fabs(determinant) <= 1e-9 * lengths)
  {
    reason = "the spacing and directions of the ITK image give no position of the voxels";
    return false;
  }
  if(n == 4)
  {
    // the fourth axis counts the volumes and is no direction in space
    bool independent = (directions[15] != 0.0);
    for(int i = 0; i < 3; i++)
      independent = independent && directions[i * 4 + 3] == 0.0 && directions[12 + i] == 0.0;
    if(independent == false)
    {
      reason = "the fourth axis of the ITK image is not independent of the axes in space";
      return false;
    }
  }

  // The volumes are the frames 1..n. ITK has no frame times: the origin and the spacing
  // of the fourth axis are taken as start of the first frame and duration of the frames
  // in seconds, as toffset and pixdim[4] of a NIfTI file without unit of time.
  const double step = (n == 4) ? spacing[3] * directions[15] : 0.0;
  const double first = (n == 4 && origin[3] > 0.0) ? origin[3] : 0.0;
  for(int k = 0; k < count; k++)
  {
    for(int i = 0; i < 12; i++)
      affines.append(m[i / 4][i % 4]);
    frames.append(k + 1);
    gates.append(1);
    beds.append(0);
    firstGate.append(k);
    starts.append(step > 0.0 ? first + k * step : 0.0);
    durations.append(step > 0.0 ? step : 0.0);
  }

  // the version of ITK that wrote the file
  if(exists(file, "ITKVersion"))
    version = datasetValue(file, "ITKVersion").toString();

  readItkMetaData(image);
  return true;
}

// The metadata of an ITK image (group MetaData: one dataset per entry) as attributes. A
// file written by libmedio has its attributes as JSON object in one entry, with the frame
// attributes ("Frames") and the frame times (FrameTimesStart, FrameDuration, s), and the
// attributes of the dictionary once more as entries of their own, which are the valid
// ones if both give a value: these are the values other programs show and change.
void CHDF5FilePrivate::readItkMetaData(hid_t image)
{
  if(exists(image, "MetaData") == false)
    return;
  HDF5Id group(HDF5Id::Group, H5Gopen2(image, "MetaData", H5P_DEFAULT));
  if(group.isValid() == false)
    return;
  const QList<QByteArray> names = linkNames(group);
  const int count = volumes();

  if(names.contains(itkJsonEntry))
  {
    const QJsonDocument document = QJsonDocument::fromJson(datasetValue(group, itkJsonEntry).toString().toUtf8());
    if(document.isObject())
    {
      mainAttributes = document.object();
      const QJsonArray objects = mainAttributes.take(QString::fromLatin1(CMedIOHeaderDictionary::FramesKey)).toArray();
      if(objects.size() == count)
        frameObjects = objects;

      // the frame times, if both are given for every volume
      const QJsonArray start = mainAttributes.take("FrameTimesStart").toArray();
      const QJsonArray duration = mainAttributes.take("FrameDuration").toArray();
      bool valid = (start.size() == count && duration.size() == count);
      for(int k = 0; valid && k < count; k++)
        valid = start[k].isDouble() && duration[k].isDouble() && duration[k].toDouble() >= 0.0;
      for(int k = 0; valid && k < count; k++)
      {
        starts[k] = start[k].toDouble();
        durations[k] = duration[k].toDouble();
      }
    }
  }

  foreach(const QByteArray& name, names)
  {
    if(name == itkJsonEntry)
      continue;
    QJsonValue value = datasetValue(group, name.constData());
    if(value.isUndefined())
      continue;

    // Other programs can often only store text: numbers of the dictionary given as text
    // are taken as numbers. A value that does not fit its key is left out.
    const QString key = QString::fromUtf8(name);
    const CMedIOHeaderDictionary::Entry* entry = CMedIOHeaderDictionary::entry(key);
    if(entry != NULL)
    {
      bool number = false;
      const double converted = value.isString() ? value.toString().trimmed().toDouble(&number) : 0.0;
      if(entry->type == CMedIOHeaderDictionary::Strings && value.isString())
      {
        // several values of a key: separated by a backslash as in DICOM
        QJsonArray strings;
        foreach(const QString& string, value.toString().split('\\'))
        {
          if(string.isEmpty() == false)
            strings.append(string);
        }
        value = strings;
      }
      else if(CMedIOHeaderDictionary::isValid(*entry, value) == false && number && std::isfinite(converted))
        value = converted;
      if(CMedIOHeaderDictionary::isValid(*entry, value) == false)
        continue;
      mainAttributes[QString::fromLatin1(entry->keyword)] = value;
    }
    else
      mainAttributes[key] = value;
  }

  // the unit of the values, if it is one of the terms of the layout
  const QString term = mainAttributes.value("Units").toString();
  if(ucumOfUnits(term) != NULL)
    units = term;
}

// numbers of an attribute (a scalar or one dimension); false if there is none
static bool numberAttribute(hid_t object, const char* name, QVector<double>& numbers)
{
  numbers.clear();
  if(H5Aexists(object, name) <= 0)
    return false;
  const QJsonValue value = attributeValue(object, name);
  if(value.isDouble())
    numbers.append(value.toDouble());
  foreach(const QJsonValue& number, value.toArray())
  {
    if(number.isDouble() == false)
      return false;
    numbers.append(number.toDouble());
  }
  return numbers.isEmpty() == false;
}

// Read the description of a MINC 2 file (the lock is held): the image
// /minc-2.0/image/0/image with the dimensions named by its attribute dimorder ("time",
// "xspace", "yspace", "zspace" in any order of the axes in space), which are described by
// the attributes of the datasets of /minc-2.0/dimensions.
bool CHDF5FilePrivate::readMinc(QString& reason)
{
  layout = CHDF5File::MINC2Image;

  if(exists(file, mincImage) == false || (dataset = H5Dopen2(file, mincImage, H5P_DEFAULT)) < 0)
  {
    reason = "the dataset /minc-2.0/image/0/image is missing";
    return false;
  }
  HDF5Id type(HDF5Id::Type, H5Dget_type(dataset));
  HDF5Id space(HDF5Id::Space, H5Dget_space(dataset));
  hsize_t size[4] = { 0, 0, 0, 0 };
  const int rank = (space.isValid() && H5Sget_simple_extent_type(space) == H5S_SIMPLE) ? H5Sget_simple_extent_ndims(space) : -1;
  QString order;
  if(type.isValid() == false || rank < 1 || stringAttribute(dataset, "dimorder", order) == false)
  {
    reason = "/minc-2.0/image/0/image is no dataset with the attribute dimorder";
    return false;
  }
  const QStringList names = order.split(',');
  if(names.contains("vector_dimension"))
  {
    reason = "the MINC image has several components per voxel (vector images are not supported)";
    return false;
  }
  const bool time = (names.value(0) == "time");
  QStringList inSpace = names.mid(time ? 1 : 0);
  inSpace.sort();
  if(rank != names.size() || rank != (time ? 4 : 3) || H5Sget_simple_extent_dims(space, size, NULL) != rank ||
     inSpace != (QStringList() << "xspace" << "yspace" << "zspace"))
  {
    reason = QString("the MINC image has the dimensions %1 (supported: xspace, yspace and zspace in any order, "
                     "after time if there is one)").arg(order);
    return false;
  }

  // The values: floating point numbers are the real values, integers are scaled from
  // their valid range to the real range of the part of the image they belong to. They
  // are returned as float32 (integers of up to 16 bits, float32) or float64.
  const H5T_class_t typeClass = H5Tget_class(type);
  if(typeClass != H5T_INTEGER && typeClass != H5T_FLOAT)
  {
    reason = "the values of /minc-2.0/image/0/image are no numbers";
    return false;
  }
  const size_t bytes = H5Tget_size(type);
  mincInteger = (typeClass == H5T_INTEGER);
  dataType = (bytes <= 2 || (typeClass == H5T_FLOAT && bytes == 4)) ? CMedIOVolume::Float32 : CMedIOVolume::Float64;
  const hsize_t limit = static_cast<hsize_t>(std::numeric_limits<short>::max());
  bool supported = true;
  for(int i = 0; i < rank; i++)
    supported = supported && size[i] >= 1 && size[i] <= limit;
  const int first = time ? 1 : 0;
  const qint64 voxels = supported ? static_cast<qint64>(size[first] * size[first + 1] * size[first + 2]) : 0;
  if(supported == false || MedIOLimits::fitsByteArray(voxels * 8) == false)
  {
    reason = "the dimensions of /minc-2.0/image/0/image are not supported";
    return false;
  }
  dataRank = rank;
  const int count = time ? static_cast<int>(size[0]) : 1;

  if(mincInteger)
  {
    // the valid range: given with the image, or the range of the data type
    QVector<double> range, low, high;
    if(numberAttribute(dataset, "valid_range", range) && range.size() == 2)
    {
      mincValid[0] = range[0];
      mincValid[1] = range[1];
    }
    else if(numberAttribute(dataset, "valid_min", low) && numberAttribute(dataset, "valid_max", high))
    {
      mincValid[0] = low[0];
      mincValid[1] = high[0];
    }
    else
    {
      const double values = std::pow(2.0, 8.0 * static_cast<double>(bytes));
      const bool hasSign = (H5Tget_sign(type) == H5T_SGN_2);
      mincValid[0] = hasSign ? -values / 2.0 : 0.0;
      mincValid[1] = hasSign ? values / 2.0 - 1.0 : values - 1.0;
    }
    if(!(mincValid[0] <= mincValid[1]))
    {
      reason = "the valid range of the MINC image is invalid";
      return false;
    }

    // The real range (image-min, image-max): one for the image, or one for every index
    // of its first or of its first two dimensions. Without it the values are not scaled.
    const QByteArray group = QByteArray(mincImage).left(QByteArray(mincImage).lastIndexOf('/') + 1);
    const QByteArray minimumPath = group + "image-min", maximumPath = group + "image-max";
    mincScaleDimensions = 0;
    mincMinimum = QVector<double>(1, mincValid[0]);
    mincMaximum = QVector<double>(1, mincValid[1]);
    if(exists(file, minimumPath) && exists(file, maximumPath))
    {
      HDF5Id minimum(HDF5Id::Dataset, H5Dopen2(file, minimumPath.constData(), H5P_DEFAULT));
      HDF5Id minimumSpace(HDF5Id::Space, minimum.isValid() ? H5Dget_space(minimum) : -1);
      const bool scalar = minimumSpace.isValid() && H5Sget_simple_extent_type(minimumSpace) == H5S_SCALAR;
      const int scales = scalar ? 0 : (minimumSpace.isValid() ? H5Sget_simple_extent_ndims(minimumSpace) : -1);
      QVector<hsize_t> dimensions;
      for(int i = 0; i < scales && i < rank; i++)
        dimensions.append(size[i]);
      bool valid = (scales >= 0 && scales <= 2 && scales <= rank);
      if(valid && scalar)
      {
        const QJsonValue low1 = datasetValue(file, minimumPath.constData()), high1 = datasetValue(file, maximumPath.constData());
        valid = low1.isDouble() && high1.isDouble();
        mincMinimum = QVector<double>(1, low1.toDouble());
        mincMaximum = QVector<double>(1, high1.toDouble());
      }
      else if(valid)
        valid = readNumbers(file, minimumPath.constData(), dimensions, mincMinimum) &&
                readNumbers(file, maximumPath.constData(), dimensions, mincMaximum);
      if(valid == false || allFinite(mincMinimum) == false || allFinite(mincMaximum) == false)
      {
        reason = "image-min and image-max of the MINC image do not give the real range of its first dimensions";
        return false;
      }
      mincScaleDimensions = scales;
    }
  }

  // The position of the voxels. Voxel index i of a dimension is at start + i x step along
  // the direction of the dimension, in the world coordinates of MINC: x towards the right,
  // y towards anterior, z towards superior. libmedio uses LPS: x and y are negated. The
  // last dimension of the image is the first voxel axis.
  double m[3][4] = { { 0.0, 0.0, 0.0, 0.0 }, { 0.0, 0.0, 0.0, 0.0 }, { 0.0, 0.0, 0.0, 0.0 } };
  for(int axis = 0; axis < 3; axis++)
  {
    const QString name = names.at(rank - 1 - axis);
    const QByteArray path = QByteArray(mincRoot) + "/dimensions/" + name.toLatin1();
    HDF5Id dimension(HDF5Id::Dataset, exists(file, path) ? H5Dopen2(file, path.constData(), H5P_DEFAULT) : -1);
    QString spacing;
    QVector<double> step, start, cosines;
    if(dimension.isValid() == false || numberAttribute(dimension, "step", step) == false || step[0] == 0.0 ||
       (stringAttribute(dimension, "spacing", spacing) && spacing.startsWith("irregular")))
    {
      reason = QString("the dimension %1 of the MINC image has no regular step").arg(name);
      return false;
    }
    dimensions[axis] = static_cast<int>(size[rank - 1 - axis]);
    if(numberAttribute(dimension, "start", start) == false)
      start = QVector<double>(1, 0.0);
    if(numberAttribute(dimension, "direction_cosines", cosines) == false || cosines.size() != 3)
    {
      cosines = QVector<double>(3, 0.0);
      cosines[name == "xspace" ? 0 : (name == "yspace" ? 1 : 2)] = 1.0;
    }
    for(int row = 0; row < 3; row++)
    {
      const double sign = (row < 2) ? -1.0 : 1.0;
      m[row][axis] = sign * cosines[row] * step[0];
      m[row][3] += sign * cosines[row] * start[0];
    }
  }
  const double determinant = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
                             m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                             m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
  double lengths = 1.0;
  bool finite = true;
  for(int axis = 0; axis < 3; axis++)
  {
    lengths *= std::sqrt(m[0][axis] * m[0][axis] + m[1][axis] * m[1][axis] + m[2][axis] * m[2][axis]);
    for(int row = 0; row < 3; row++)
      finite = finite && std::isfinite(m[row][axis]) && std::isfinite(m[row][3]);
  }
  if(finite == false || std::fabs(determinant) <= 1e-9 * lengths)
  {
    reason = "the steps and direction cosines of the MINC image give no position of the voxels";
    return false;
  }

  // The frames 1..n: their start times are the values of the dimension time, or its
  // start and step, their durations the values of time-width, or the step (s).
  QVector<double> times(count, 0.0), widths(count, 0.0);
  if(time)
  {
    const QByteArray path = QByteArray(mincRoot) + "/dimensions/time";
    const QVector<hsize_t> perFrame = QVector<hsize_t>() << static_cast<hsize_t>(count);
    HDF5Id dimension(HDF5Id::Dataset, exists(file, path) ? H5Dopen2(file, path.constData(), H5P_DEFAULT) : -1);
    QVector<double> values, step, start;
    const bool regular = dimension.isValid() && numberAttribute(dimension, "step", step) && step[0] > 0.0;
    if(dimension.isValid() && readNumbers(file, path.constData(), perFrame, values) && allFinite(values))
      times = values;
    else if(regular)
    {
      if(numberAttribute(dimension, "start", start) == false)
        start = QVector<double>(1, 0.0);
      for(int k = 0; k < count; k++)
        times[k] = start[0] + k * step[0];
    }
    const QByteArray widthPath = QByteArray(mincRoot) + "/info/time-width";
    if(exists(file, widthPath) && readNumbers(file, widthPath.constData(), perFrame, values) && allFinite(values))
      widths = values;
    else if(regular)
      widths = QVector<double>(count, step[0]);
    for(int k = 0; k < count; k++)
    {
      if(std::isfinite(times[k]) == false || times[k] < 0.0)
        times[k] = 0.0;
      if(std::isfinite(widths[k]) == false || widths[k] < 0.0)
        widths[k] = 0.0;
    }
  }
  for(int k = 0; k < count; k++)
  {
    for(int i = 0; i < 12; i++)
      affines.append(m[i / 4][i % 4]);
    frames.append(k + 1);
    gates.append(1);
    beds.append(0);
    firstGate.append(k);
    starts.append(times[k]);
    durations.append(widths[k]);
  }

  // the version of the MINC library that wrote the file
  HDF5Id root(HDF5Id::Group, H5Gopen2(file, mincRoot, H5P_DEFAULT));
  if(root.isValid())
    stringAttribute(root, "minc_version", version);

  readMincInfo();
  return true;
}

// The attributes of a MINC 2 file: the attributes of the variables of /minc-2.0/info
// (patient, study, acquisition, ...) are the native fields of the file, in the section
// "MINC" by variable. Those with one meaning and unit are attributes of the dictionary.
void CHDF5FilePrivate::readMincInfo()
{
  const QByteArray path = QByteArray(mincRoot) + "/info";
  if(exists(file, path) == false)
    return;
  HDF5Id info(HDF5Id::Group, H5Gopen2(file, path.constData(), H5P_DEFAULT));
  if(info.isValid() == false)
    return;

  QJsonObject section;
  foreach(const QByteArray& name, linkNames(info))
  {
    HDF5Id variable(HDF5Id::Dataset, H5Dopen2(info, name.constData(), H5P_DEFAULT));
    HDF5Id variableSpace(HDF5Id::Space, variable.isValid() ? H5Dget_space(variable) : -1);
    // (the variables of the attributes are scalars; others hold data, e.g. time-width)
    if(variableSpace.isValid() == false || H5Sget_simple_extent_type(variableSpace) != H5S_SCALAR)
      continue;
    if(name == mincJsonVariable)
    {
      // A file written by libmedio: all attributes as JSON object with the frame
      // attributes ("Frames") and the frame times (FrameTimesStart, FrameDuration, s).
      // The fields of the file, which other programs show and change, are the valid ones
      // if both give a value, and so are the frame times of the dimension time.
      QString json;
      const QJsonDocument document = stringAttribute(variable, "json", json) ? QJsonDocument::fromJson(json.toUtf8())
                                                                             : QJsonDocument();
      if(document.isObject())
      {
        const int count = volumes();
        mainAttributes = document.object();
        mainAttributes.remove(QString::fromLatin1(mincSection));
        const QJsonArray objects = mainAttributes.take(QString::fromLatin1(CMedIOHeaderDictionary::FramesKey)).toArray();
        if(objects.size() == count)
          frameObjects = objects;
        const QJsonArray start = mainAttributes.take("FrameTimesStart").toArray();
        const QJsonArray duration = mainAttributes.take("FrameDuration").toArray();
        if(dataRank == 3 && start.size() == 1 && duration.size() == 1 && start[0].isDouble() && duration[0].isDouble() &&
           start[0].toDouble() >= 0.0 && duration[0].toDouble() >= 0.0)
        {
          starts[0] = start[0].toDouble();
          durations[0] = duration[0].toDouble();
        }
      }
      continue;
    }
    QJsonObject fields;
    foreach(const QByteArray& attribute, attributeNames(variable))
    {
      // (the description of the variable itself is no field)
      if(attribute == "varid" || attribute == "vartype" || attribute == "version" || attribute == "dimorder")
        continue;
      const QJsonValue value = attributeValue(variable, attribute.constData());
      if(value.isUndefined() == false)
        fields[QString::fromUtf8(attribute)] = value;
    }
    if(fields.isEmpty() == false)
      section[QString::fromUtf8(name)] = fields;
  }
  // the unit of the values, if it is one of the terms of the layout MEDIO-IMAGE
  const QString term = mainAttributes.value("Units").toString();
  if(ucumOfUnits(term) != NULL)
    units = term;

  if(section.isEmpty())
    return;
  mainAttributes[QString::fromLatin1(mincSection)] = section;

  const QJsonObject patient = section.value("patient").toObject();
  const QJsonObject acquisition = section.value("acquisition").toObject();
  if(patient.value("full_name").isString() && patient.value("full_name").toString().isEmpty() == false)
    mainAttributes["PatientName"] = patient.value("full_name");
  if(patient.value("identification").isString() && patient.value("identification").toString().isEmpty() == false)
    mainAttributes["PatientID"] = patient.value("identification");
  if(patient.value("weight").isDouble() && patient.value("weight").toDouble() > 0.0)
    mainAttributes["PatientWeight"] = patient.value("weight");     // kg
  const QString birthdate = patient.value("birthdate").toString();
  if(QRegExp("^\\d{8}$").exactMatch(birthdate) && QDate::fromString(birthdate, "yyyyMMdd").isValid())
    mainAttributes["PatientBirthDate"] = QDate::fromString(birthdate, "yyyyMMdd").toString(Qt::ISODate);
  const QString sex = patient.value("sex").toString();
  if(sex.startsWith("male") || sex.startsWith("female") || sex.startsWith("other"))
    mainAttributes["PatientSex"] = QString(sex.startsWith("male") ? "M" : (sex.startsWith("female") ? "F" : "O"));
  if(acquisition.value("radionuclide_halflife").isDouble() && acquisition.value("radionuclide_halflife").toDouble() > 0.0)
    mainAttributes["RadionuclideHalfLife"] = acquisition.value("radionuclide_halflife");   // s
  if(acquisition.value("tracer").isString() && acquisition.value("tracer").toString().isEmpty() == false)
    mainAttributes["Radiopharmaceutical"] = acquisition.value("tracer");

  // the injected dose, if its unit is given and known (Bq)
  const QString unit = acquisition.value("dose_units").toString().trimmed().toLower();
  double factor = 0.0;
  if(unit == "bq")
    factor = 1.0;
  else if(unit == "kbq")
    factor = 1e3;
  else if(unit == "mbq")
    factor = 1e6;
  else if(unit == "gbq")
    factor = 1e9;
  else if(unit == "mcurie" || unit == "mci")
    factor = 3.7e7;
  else if(unit == "ucurie" || unit == "uci")
    factor = 3.7e4;
  if(factor > 0.0 && acquisition.value("injection_dose").isDouble() && acquisition.value("injection_dose").toDouble() > 0.0)
    mainAttributes["RadionuclideTotalDose"] = MedIOHeaderMapping::number(acquisition.value("injection_dose").toDouble() * factor);
}

// The values of a volume of a MINC 2 file in the data type of the volumes. Integers are
// read as they are stored and scaled: a value v of the valid range [low, high] is
// minimum + (v - low) x (maximum - minimum) / (high - low) with the real range of the
// part of the image it belongs to; values outside of the valid range are taken as its limits.
bool CHDF5FilePrivate::readMincVolume(int volume, char* values)
{
  const bool time = (dataRank == 4);
  const hsize_t n[3] = { static_cast<hsize_t>(dimensions[2]), static_cast<hsize_t>(dimensions[1]),
                         static_cast<hsize_t>(dimensions[0]) };
  const hsize_t start[4] = { time ? static_cast<hsize_t>(volume) : 0, 0, 0, 0 };
  const hsize_t count[4] = { time ? 1 : n[0], time ? n[0] : n[1], time ? n[1] : n[2], n[2] };
  const qint64 voxels = static_cast<qint64>(n[0] * n[1] * n[2]);
  const bool float64 = (dataType == CMedIOVolume::Float64);

  HDF5Id fileSpace(HDF5Id::Space, H5Dget_space(dataset));
  HDF5Id memorySpace(HDF5Id::Space, H5Screate_simple(3, n, NULL));
  if(fileSpace.isValid() == false || memorySpace.isValid() == false ||
     H5Sselect_hyperslab(fileSpace, H5S_SELECT_SET, start, NULL, count, NULL) < 0)
    return false;
  if(mincInteger == false)
    return H5Dread(dataset, float64 ? H5T_NATIVE_DOUBLE : H5T_NATIVE_FLOAT, memorySpace, fileSpace, H5P_DEFAULT, values) >= 0;

  QVector<double> stored(static_cast<int>(voxels));
  if(H5Dread(dataset, H5T_NATIVE_DOUBLE, memorySpace, fileSpace, H5P_DEFAULT, stored.data()) < 0)
    return false;

  // the parts of the volume with a real range of their own: the volume, or the indices
  // of its first one or two dimensions
  const int own = qBound(0, mincScaleDimensions - (time ? 1 : 0), 2);
  const qint64 parts = (own == 0) ? 1 : (own == 1 ? static_cast<qint64>(n[0]) : static_cast<qint64>(n[0] * n[1]));
  const qint64 partSize = voxels / parts;
  // the ranges of the volume in image-min and image-max
  const qint64 perVolume = (mincScaleDimensions == 0) ? 0 : ((time && mincScaleDimensions == 1) ? 1 : parts);
  const qint64 offset = (time && mincScaleDimensions > 0) ? volume * perVolume : 0;
  const double low = mincValid[0], high = mincValid[1];
  float* single = reinterpret_cast<float*>(values);
  double* wide = reinterpret_cast<double*>(values);
  for(qint64 part = 0; part < parts; part++)
  {
    const qint64 index = (mincScaleDimensions == 0) ? 0 : offset + ((time && mincScaleDimensions == 1) ? 0 : part);
    if(index >= mincMinimum.size() || index >= mincMaximum.size())
      return false;
    const double minimum = mincMinimum[static_cast<int>(index)], maximum = mincMaximum[static_cast<int>(index)];
    const double slope = (high > low) ? (maximum - minimum) / (high - low) : 0.0;
    for(qint64 i = part * partSize; i < (part + 1) * partSize; i++)
    {
      const double value = minimum + (qBound(low, stored[static_cast<int>(i)], high) - low) * slope;
      if(float64)
        wide[i] = value;
      else
        single[i] = static_cast<float>(value);
    }
  }
  return true;
}

// create the new file under a temporary name in the directory of fileName (the lock is held)
bool CHDF5FilePrivate::create(const QString& fileName, QString& reason)
{
  // the lowest file format versions, so that every HDF5 library reads the file
  const hid_t properties = H5Pcreate(H5P_FILE_ACCESS);
  if(properties >= 0)
  {
#if H5_VERSION_GE(1, 10, 2)
    if(H5Pset_libver_bounds(properties, H5F_LIBVER_EARLIEST, H5F_LIBVER_V18) < 0)
      H5Pset_libver_bounds(properties, H5F_LIBVER_V18, H5F_LIBVER_V18);
#endif
    // A unique name: the HDF5 library creates the file by its name, and only if there is
    // no file of that name (another name is tried if one appeared in the meantime). So
    // the file has the access rights of every new file, those the umask gives; a file
    // reserved with QTemporaryFile would be one for the user alone (mode 0600).
    for(int attempt = 0; attempt < 100 && file < 0; attempt++)
    {
      const QString name = MedIOFileMode::unusedName(fileName, ".tmp");
      if(name.isEmpty())
        break;
      file = H5Fcreate(QFile::encodeName(name).constData(), H5F_ACC_EXCL, H5P_DEFAULT, properties);
      if(file >= 0)
        temporaryName = name;
      else if(QFileInfo::exists(name) == false)
        break;
    }
    H5Pclose(properties);
  }
  if(file < 0)
  {
    reason = QString("the HDF5 library cannot create a file in the directory of %1").arg(fileName);
    return false;
  }

  layout = layoutOfNewFile(fileName);
  if(layout == CHDF5File::ITKImage)
  {
    // the groups of an image of ITK; everything else is written with the volumes and
    // when the file is completed (writeItk())
    HDF5Id images(HDF5Id::Group, H5Gcreate2(file, "ITKImage", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT));
    HDF5Id first(HDF5Id::Group, images.isValid() ? H5Gcreate2(images, "0", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT) : -1);
    HDF5Id metaData(HDF5Id::Group, first.isValid() ? H5Gcreate2(first, "MetaData", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT) : -1);
    if(metaData.isValid() == false)
    {
      reason = "cannot write the HDF5 file";
      return false;
    }
    return true;
  }

  if(layout == CHDF5File::MINC2Image)
  {
    // the groups of a MINC 2 file; everything else is written with the volumes and when
    // the file is completed (writeMinc())
    HDF5Id root(HDF5Id::Group, H5Gcreate2(file, mincRoot, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT));
    HDF5Id dimensionGroup(HDF5Id::Group, root.isValid() ? H5Gcreate2(root, "dimensions", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT) : -1);
    HDF5Id info(HDF5Id::Group, root.isValid() ? H5Gcreate2(root, "info", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT) : -1);
    HDF5Id images(HDF5Id::Group, root.isValid() ? H5Gcreate2(root, "image", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT) : -1);
    HDF5Id first(HDF5Id::Group, images.isValid() ? H5Gcreate2(images, "0", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT) : -1);
    if(dimensionGroup.isValid() == false || info.isValid() == false || first.isValid() == false)
    {
      reason = "cannot write the HDF5 file";
      return false;
    }
    return true;
  }

  HDF5Id image(HDF5Id::Group, H5Gcreate2(file, "image", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT));
  HDF5Id volumes(HDF5Id::Group, image.isValid() ? H5Gcreate2(image, "volumes", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT) : -1);
  if(volumes.isValid() == false ||
     writeTextAttribute(file, "Format", QString::fromLatin1(layoutName)) == false ||
     writeTextAttribute(file, "FormatVersion", QString::fromLatin1(layoutVersion)) == false ||
     writeTextAttribute(file, "Creator", QString("%1 %2").arg(PROJECT_LONGNAME, PROJECT_VERSION)) == false)
  {
    reason = "cannot write the HDF5 file";
    return false;
  }

  return true;
}

// The dataset of the voxels for volumes of dimensions and dataType: chunks of whole planes
// of one volume, shuffle and deflate. With four dimensions it takes any number of
// volumes (/image/data, ITK: VoxelData of an image with four dimensions, MINC 2: the image
// with the dimension time), with three it is the one volume of an ITK image or MINC 2 file.
bool CHDF5FilePrivate::createDataset(int rank)
{
  const hsize_t nz = static_cast<hsize_t>(dimensions[2]);
  const hsize_t ny = static_cast<hsize_t>(dimensions[1]);
  const hsize_t nx = static_cast<hsize_t>(dimensions[0]);
  const qint64 planeBytes = static_cast<qint64>(nx * ny) * CMedIOVolume::bytesPerVoxel(dataType);
  const hsize_t planes = static_cast<hsize_t>(qBound<qint64>(1, maxChunkBytes / planeBytes, static_cast<qint64>(nz)));
  const hsize_t size[4] = { 0, nz, ny, nx };
  const hsize_t maximum[4] = { H5S_UNLIMITED, nz, ny, nx };
  const hsize_t chunk[4] = { 1, planes, ny, nx };

  // (three dimensions: the last three of the arrays)
  const int skip = (rank == 3) ? 1 : 0;
  HDF5Id space(HDF5Id::Space, H5Screate_simple(rank, size + skip, maximum + skip));
  const hid_t properties = H5Pcreate(H5P_DATASET_CREATE);
  bool result = space.isValid() && properties >= 0 && H5Pset_chunk(properties, rank, chunk + skip) >= 0;
  if(result && H5Zfilter_avail(H5Z_FILTER_DEFLATE) > 0)
    result = H5Pset_shuffle(properties) >= 0 && H5Pset_deflate(properties, deflateLevel) >= 0;
  if(result)
    dataset = H5Dcreate2(file, layout == CHDF5File::ITKImage ? "ITKImage/0/VoxelData"
                                                             : (layout == CHDF5File::MINC2Image ? mincImage : "image/data"),
                         dataType == CMedIOVolume::Float64 ? H5T_IEEE_F64LE : H5T_IEEE_F32LE, space,
                         H5P_DEFAULT, properties, H5P_DEFAULT);
  if(properties >= 0)
    H5Pclose(properties);
  dataRank = rank;

  return result && dataset >= 0;
}

// the voxels of a volume; the dataset grows by the volumes written
bool CHDF5FilePrivate::writeVolume(int volume, const QByteArray& data)
{
  const hsize_t nz = static_cast<hsize_t>(dimensions[2]);
  const hsize_t ny = static_cast<hsize_t>(dimensions[1]);
  const hsize_t nx = static_cast<hsize_t>(dimensions[0]);

  if(dataRank == 3)
  {
    // the one volume of an ITK image or MINC 2 file
    return volume == 0 && H5Dwrite(dataset, dataType == CMedIOVolume::Float64 ? H5T_NATIVE_DOUBLE : H5T_NATIVE_FLOAT,
                                   H5S_ALL, H5S_ALL, H5P_DEFAULT, data.constData()) >= 0;
  }

  HDF5Id current(HDF5Id::Space, H5Dget_space(dataset));
  hsize_t size[4] = { 0, 0, 0, 0 };
  if(current.isValid() == false || H5Sget_simple_extent_dims(current, size, NULL) != 4)
    return false;
  if(static_cast<hsize_t>(volume) >= size[0])
  {
    size[0] = static_cast<hsize_t>(volume) + 1;
    if(H5Dset_extent(dataset, size) < 0)
      return false;
  }

  const hsize_t start[4] = { static_cast<hsize_t>(volume), 0, 0, 0 };
  const hsize_t count[4] = { 1, nz, ny, nx };
  const hsize_t memorySize[3] = { nz, ny, nx };
  HDF5Id fileSpace(HDF5Id::Space, H5Dget_space(dataset));
  HDF5Id memorySpace(HDF5Id::Space, H5Screate_simple(3, memorySize, NULL));
  return fileSpace.isValid() && memorySpace.isValid() &&
         H5Sselect_hyperslab(fileSpace, H5S_SELECT_SET, start, NULL, count, NULL) >= 0 &&
         H5Dwrite(dataset, dataType == CMedIOVolume::Float64 ? H5T_NATIVE_DOUBLE : H5T_NATIVE_FLOAT, memorySpace,
                  fileSpace, H5P_DEFAULT, data.constData()) >= 0;
}

// A volume of an ITK image or MINC 2 file. An image of one volume has three dimensions,
// an image of several volumes four: the first volume is kept until a second one is written
// or the file is completed (writeItk(), writeMinc()), as the dataset cannot get a
// dimension afterwards.
bool CHDF5FilePrivate::writeImageVolume(int volume, const QByteArray& data)
{
  if(dataset < 0)
  {
    if(volume == 0)
    {
      pending = data;
      return true;
    }
    if(createDataset(4) == false || writeVolume(0, pending) == false)
      return false;
    pending.clear();
  }
  return writeVolume(volume, data);
}

// a string as ITK stores it: a dataset of one string of variable length with the
// character set ASCII (ITK does not read strings declared as UTF-8), holding UTF-8
static bool writeItkString(hid_t location, const char* name, const QString& string)
{
  const hsize_t one = 1;
  const QByteArray utf8 = string.toUtf8();
  const char* const text = utf8.constData();
  HDF5Id type(HDF5Id::Type, H5Tcopy(H5T_C_S1));
  HDF5Id space(HDF5Id::Space, H5Screate_simple(1, &one, NULL));
  if(type.isValid() == false || space.isValid() == false || H5Tset_size(type, H5T_VARIABLE) < 0)
    return false;
  HDF5Id dataset(HDF5Id::Dataset, H5Dcreate2(location, name, type, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT));
  return dataset.isValid() && H5Dwrite(dataset, type, H5S_ALL, H5S_ALL, H5P_DEFAULT, &text) >= 0;
}

// Complete an image of ITK (docs/hdf5.md): the voxels of an image of one volume, the
// dimensions, origin, spacing and directions, and the attributes as entries of the
// metadata of the image.
bool CHDF5FilePrivate::writeItk()
{
  const int count = volumes();
  if(dataset < 0 && (createDataset(3) == false || writeVolume(0, pending) == false))
    return false;
  pending.clear();
  HDF5Id image(HDF5Id::Group, H5Gopen2(file, itkImage, H5P_DEFAULT));
  HDF5Id metaData(HDF5Id::Group, image.isValid() ? H5Gopen2(image, "MetaData", H5P_DEFAULT) : -1);
  if(metaData.isValid() == false)
    return false;

  // The fourth axis of ITK has an origin and a spacing only: the start of the first
  // frame and the duration of the frames (s), if all frames have the same duration and
  // follow each other without a gap. The times of every frame are in the JSON object.
  const int n = dataRank;
  bool regular = (durations[0] > 0.0);
  for(int k = 1; k < count; k++)
    regular = regular && std::fabs(durations[k] - durations[0]) <= 1e-6 * durations[0] &&
              std::fabs(starts[k] - (starts[0] + k * durations[0])) <= 1e-6 * (starts[0] + k * durations[0]);

  QVector<double> dimension, origin, spacing, directions(n * n, 0.0);
  for(int axis = 0; axis < 3; axis++)
  {
    // the affine of the volumes: column axis is the step along the axis (mm, LPS)
    const double step[3] = { affines[axis], affines[4 + axis], affines[8 + axis] };
    const double length = std::sqrt(step[0] * step[0] + step[1] * step[1] + step[2] * step[2]);
    dimension.append(dimensions[axis]);
    origin.append(affines[axis * 4 + 3]);
    spacing.append(length);
    for(int row = 0; row < 3; row++)
      directions[axis * n + row] = step[row] / length;
  }
  if(n == 4)
  {
    dimension.append(count);
    origin.append(regular ? starts[0] : 0.0);
    spacing.append(regular ? durations[0] : 1.0);
    directions[15] = 1.0;
  }
  const QVector<hsize_t> perAxis = QVector<hsize_t>() << static_cast<hsize_t>(n);
  if(writeNumbers(image, "Dimension", H5T_STD_U64LE, perAxis, dimension, NULL) == false ||
     writeNumbers(image, "Origin", H5T_IEEE_F64LE, perAxis, origin, NULL) == false ||
     writeNumbers(image, "Spacing", H5T_IEEE_F64LE, perAxis, spacing, NULL) == false ||
     writeNumbers(image, "Directions", H5T_IEEE_F64LE, QVector<hsize_t>() << static_cast<hsize_t>(n) << static_cast<hsize_t>(n),
                  directions, NULL) == false ||
     writeItkString(image, "VoxelType", dataType == CMedIOVolume::Float64 ? "DOUBLE" : "FLOAT") == false)
    return false;

  // The attributes of the dictionary as entries of their own. ITK reads a file only if
  // every entry is a dataset of one string or of numbers, and many programs show strings
  // only: all values are written as text, several values of a key separated by a
  // backslash as in DICOM. Code sequences, the native fields and other keys are in the
  // JSON object only.
  for(QJsonObject::const_iterator it = mainAttributes.constBegin(); it != mainAttributes.constEnd(); ++it)
  {
    const CMedIOHeaderDictionary::Entry* entry = CMedIOHeaderDictionary::entry(it.key());
    if(entry == NULL || entry->scope != CMedIOHeaderDictionary::MainHeader || entry->type == CMedIOHeaderDictionary::Code ||
       CMedIOHeaderDictionary::isValid(*entry, it.value()) == false)
      continue;

    QString text;
    if(entry->type == CMedIOHeaderDictionary::Number)
    {
      // the number as JSON writes it: the shortest text that gives the same number
      const QString array = QString::fromLatin1(QJsonDocument(QJsonArray() << it.value()).toJson(QJsonDocument::Compact));
      text = array.mid(1, array.size() - 2);
    }
    else if(entry->type == CMedIOHeaderDictionary::Strings)
    {
      QStringList strings;
      foreach(const QJsonValue& string, it.value().toArray())
        strings.append(string.toString());
      text = strings.join('\\');
    }
    else
      text = it.value().toString();
    if(writeItkString(metaData, entry->keyword, text) == false)
      return false;
  }

  // all attributes with those of the frames and the frame times
  QJsonObject all = mainAttributes;
  QJsonArray start, duration;
  for(int k = 0; k < count; k++)
  {
    start.append(MedIOHeaderMapping::number(starts[k]));
    duration.append(MedIOHeaderMapping::number(durations[k]));
  }
  all[QString::fromLatin1(CMedIOHeaderDictionary::FramesKey)] = frameObjects;
  all["FrameTimesStart"] = start;
  all["FrameDuration"] = duration;
  return writeItkString(metaData, itkJsonEntry, QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact)));
}

// a string attribute as the MINC library writes it: of fixed length, ended by a null character
static bool writeMincText(hid_t object, const char* name, const QString& string)
{
  const QByteArray utf8 = string.toUtf8();
  HDF5Id type(HDF5Id::Type, H5Tcopy(H5T_C_S1));
  HDF5Id space(HDF5Id::Space, H5Screate(H5S_SCALAR));
  if(type.isValid() == false || space.isValid() == false || H5Tset_size(type, static_cast<size_t>(utf8.size()) + 1) < 0)
    return false;
  HDF5Id attribute(HDF5Id::Attribute, H5Acreate2(object, name, type, space, H5P_DEFAULT, H5P_DEFAULT));
  return attribute.isValid() && H5Awrite(attribute, type, utf8.constData()) >= 0;
}

// a number attribute of a MINC variable (scalar) or one with several numbers
static bool writeMincNumbers(hid_t object, const char* name, const QVector<double>& numbers, hid_t fileType = H5T_IEEE_F64LE)
{
  const hsize_t count = static_cast<hsize_t>(numbers.size());
  HDF5Id space(HDF5Id::Space, count == 1 ? H5Screate(H5S_SCALAR) : H5Screate_simple(1, &count, NULL));
  if(space.isValid() == false || count == 0)
    return false;
  HDF5Id attribute(HDF5Id::Attribute, H5Acreate2(object, name, fileType, space, H5P_DEFAULT, H5P_DEFAULT));
  return attribute.isValid() && H5Awrite(attribute, H5T_NATIVE_DOUBLE, numbers.constData()) >= 0;
}

static bool writeMincNumber(hid_t object, const char* name, double number, hid_t fileType = H5T_IEEE_F64LE)
{
  return writeMincNumbers(object, name, QVector<double>(1, number), fileType);
}

// A variable of a MINC 2 file, a dataset with the attributes that describe it: without
// values a scalar (the variables that only have attributes), with one value and scalar set
// a number, otherwise the values of a dimension. Returns the open dataset, or -1.
static hid_t createMincVariable(hid_t location, const char* name, const char* variableType,
                                const QVector<double>& values = QVector<double>(), bool scalar = true)
{
  const hsize_t count = static_cast<hsize_t>(values.size());
  const double none = 0.0;
  HDF5Id space(HDF5Id::Space, (scalar || count == 0) ? H5Screate(H5S_SCALAR) : H5Screate_simple(1, &count, NULL));
  if(space.isValid() == false)
    return -1;
  const hid_t variable = H5Dcreate2(location, name, count == 0 ? H5T_STD_I32LE : H5T_IEEE_F64LE, space,
                                    H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
  if(variable >= 0 &&
     (H5Dwrite(variable, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, count == 0 ? &none : values.constData()) < 0 ||
      writeMincText(variable, "varid", "MINC standard variable") == false ||
      writeMincText(variable, "vartype", QString::fromLatin1(variableType)) == false ||
      writeMincText(variable, "version", "MINC Version    1.0") == false))
  {
    H5Dclose(variable);
    return -1;
  }
  return variable;
}

// the determinant of the matrix with the columns a, b and c
static double determinant(const double* a, const double* b, const double* c)
{
  return a[0] * (b[1] * c[2] - b[2] * c[1]) - b[0] * (a[1] * c[2] - a[2] * c[1]) + c[0] * (a[1] * b[2] - a[2] * b[1]);
}

// Complete a MINC 2 file (docs/hdf5.md): the voxels of an image of one volume, the
// variables of the dimensions, the range of the values, and the attributes as variables
// of /minc-2.0/info.
bool CHDF5FilePrivate::writeMinc()
{
  const int count = volumes();
  if(dataset < 0 && (createDataset(3) == false || writeVolume(0, pending) == false))
    return false;
  pending.clear();
  const bool time = (dataRank == 4);
  HDF5Id root(HDF5Id::Group, H5Gopen2(file, mincRoot, H5P_DEFAULT));
  HDF5Id dimensionGroup(HDF5Id::Group, root.isValid() ? H5Gopen2(root, "dimensions", H5P_DEFAULT) : -1);
  HDF5Id info(HDF5Id::Group, root.isValid() ? H5Gopen2(root, "info", H5P_DEFAULT) : -1);
  HDF5Id image(HDF5Id::Group, H5Gopen2(file, QByteArray(mincImage).left(QByteArray(mincImage).lastIndexOf('/')).constData(),
                                       H5P_DEFAULT));
  if(dimensionGroup.isValid() == false || info.isValid() == false || image.isValid() == false ||
     writeMincText(root, "history", QString("%1 %2\n").arg(PROJECT_LONGNAME, PROJECT_VERSION)) == false)
    return false;

  // The voxel axes in the world coordinates of MINC (x towards the right, y towards
  // anterior, z towards superior; the affine is LPS: x and y are negated): the direction
  // and the step of every axis, and the position of the first voxel.
  double direction[3][3], step[3];
  const double first[3] = { -affines[3], -affines[7], affines[11] };
  for(int axis = 0; axis < 3; axis++)
  {
    const double column[3] = { -affines[axis], -affines[4 + axis], affines[8 + axis] };
    step[axis] = std::sqrt(column[0] * column[0] + column[1] * column[1] + column[2] * column[2]);
    for(int row = 0; row < 3; row++)
      direction[axis][row] = column[row] / step[axis];
  }

  // Every voxel axis is one of the dimensions xspace, yspace and zspace: the one it mostly
  // runs along, as the MINC tools expect it. Its direction cosines point towards the
  // positive side of that axis, the step is negative if the voxels run the other way.
  static const int orders[6][3] = { { 0, 1, 2 }, { 0, 2, 1 }, { 1, 0, 2 }, { 1, 2, 0 }, { 2, 0, 1 }, { 2, 1, 0 } };
  static const char* const names[3] = { "xspace", "yspace", "zspace" };
  static const char* const comments[3] = { "X increases from patient left to right",
                                           "Y increases from patient posterior to anterior",
                                           "Z increases from patient inferior to superior" };
  int order = 0;
  double best = -1.0;
  for(int i = 0; i < 6; i++)
  {
    const double sum = std::fabs(direction[0][orders[i][0]]) + std::fabs(direction[1][orders[i][1]]) +
                       std::fabs(direction[2][orders[i][2]]);
    if(sum > best + 1e-12)
    {
      best = sum;
      order = i;
    }
  }
  for(int axis = 0; axis < 3; axis++)
  {
    if(direction[axis][orders[order][axis]] < 0.0)
    {
      step[axis] = -step[axis];
      for(int row = 0; row < 3; row++)
        direction[axis][row] = -direction[axis][row];
    }
    // (no negative zeros in the file)
    for(int row = 0; row < 3; row++)
      direction[axis][row] += 0.0;
  }

  // The start of a dimension is the position of the first voxel along its direction:
  // first = sum of start x direction over the three dimensions.
  const double all = determinant(direction[0], direction[1], direction[2]);
  const double start[3] = { determinant(first, direction[1], direction[2]) / all,
                            determinant(direction[0], first, direction[2]) / all,
                            determinant(direction[0], direction[1], first) / all };
  QString dimensionOrder = time ? "time" : "";
  for(int axis = 2; axis >= 0; axis--)
  {
    const int name = orders[order][axis];
    dimensionOrder += QString(dimensionOrder.isEmpty() ? "" : ",") + names[name];
    HDF5Id variable(HDF5Id::Dataset, createMincVariable(dimensionGroup, names[name], "dimension____"));
    if(variable.isValid() == false || std::isfinite(start[axis]) == false ||
       writeMincText(variable, "comments", comments[name]) == false ||
       writeMincText(variable, "alignment", "centre") == false ||
       writeMincText(variable, "spacing", "regular__") == false ||
       writeMincText(variable, "units", "mm") == false ||
       writeMincNumber(variable, "length", dimensions[axis], H5T_STD_U32LE) == false ||
       writeMincNumber(variable, "start", start[axis] + 0.0) == false ||
       writeMincNumber(variable, "step", step[axis]) == false ||
       writeMincNumbers(variable, "direction_cosines", QVector<double>() << direction[axis][0] << direction[axis][1]
                                                                         << direction[axis][2]) == false)
      return false;
  }

  if(time)
  {
    // The dimension time holds the start of every frame and the variable time-width its
    // duration (s). Frames of the same duration that follow each other without a gap are
    // a regular dimension with a start and a step, which more programs read.
    bool regular = (durations[0] > 0.0);
    for(int k = 1; k < count; k++)
      regular = regular && std::fabs(durations[k] - durations[0]) <= 1e-6 * durations[0] &&
                std::fabs(starts[k] - (starts[0] + k * durations[0])) <= 1e-6 * (starts[0] + k * durations[0]);
    const QString spacing = regular ? "regular__" : "irregular";
    HDF5Id variable(HDF5Id::Dataset, createMincVariable(dimensionGroup, "time", "dimension____", starts, false));
    HDF5Id width(HDF5Id::Dataset, createMincVariable(info, "time-width", "dim-width____", durations, false));
    if(variable.isValid() == false || width.isValid() == false ||
       writeMincText(variable, "dimorder", "time") == false ||
       writeMincText(variable, "alignment", "start_") == false ||
       writeMincText(variable, "spacing", spacing) == false ||
       writeMincText(variable, "units", "s") == false ||
       writeMincNumber(variable, "length", count, H5T_STD_U32LE) == false ||
       (regular && (writeMincNumber(variable, "start", starts[0]) == false ||
                    writeMincNumber(variable, "step", durations[0]) == false)) ||
       writeMincText(width, "dimorder", "time") == false ||
       writeMincText(width, "spacing", spacing) == false ||
       writeMincText(width, "filtertype", "square____") == false ||
       writeMincText(width, "units", "s") == false ||
       (regular && writeMincNumber(width, "width", durations[0]) == false))
      return false;
  }

  // The image: floating point numbers are the real values. Its valid range is the range
  // of its values, image-min and image-max give the range of every frame.
  double low = writtenMinimum[0], high = writtenMaximum[0];
  for(int k = 1; k < count; k++)
  {
    low = qMin(low, writtenMinimum[k]);
    high = qMax(high, writtenMaximum[k]);
  }
  HDF5Id minimum(HDF5Id::Dataset, createMincVariable(image, "image-min", "var_attribute", writtenMinimum, time == false));
  HDF5Id maximum(HDF5Id::Dataset, createMincVariable(image, "image-max", "var_attribute", writtenMaximum, time == false));
  if(minimum.isValid() == false || maximum.isValid() == false ||
     (time && (writeMincText(minimum, "dimorder", "time") == false || writeMincText(maximum, "dimorder", "time") == false)) ||
     writeMincText(dataset, "varid", "MINC standard variable") == false ||
     writeMincText(dataset, "vartype", "group________") == false ||
     writeMincText(dataset, "version", "MINC Version    1.0") == false ||
     writeMincText(dataset, "complete", "true_") == false ||
     writeMincText(dataset, "dimorder", dimensionOrder) == false ||
     writeMincNumbers(dataset, "valid_range", QVector<double>() << low << high,
                      dataType == CMedIOVolume::Float64 ? H5T_IEEE_F64LE : H5T_IEEE_F32LE) == false)
    return false;

  return writeMincInfo(info);
}

// The attributes of a MINC 2 file: the native fields of the section "MINC" as attributes
// of the variables of /minc-2.0/info, those the attributes of the dictionary give (see
// readMincInfo()) with their values, and all attributes with those of the frames and the
// frame times as JSON object of the variable medio.
bool CHDF5FilePrivate::writeMincInfo(hid_t info)
{
  QJsonObject section = mainAttributes.value(QString::fromLatin1(mincSection)).toObject();
  QJsonObject patient = section.value("patient").toObject();
  QJsonObject acquisition = section.value("acquisition").toObject();
  const QString name = mainAttributes.value("PatientName").toString(), id = mainAttributes.value("PatientID").toString();
  const QString sex = mainAttributes.value("PatientSex").toString();
  const QDate birthDate = QDate::fromString(mainAttributes.value("PatientBirthDate").toString(), Qt::ISODate);
  const double weight = mainAttributes.value("PatientWeight").toDouble();
  const double halfLife = mainAttributes.value("RadionuclideHalfLife").toDouble();
  const double dose = mainAttributes.value("RadionuclideTotalDose").toDouble();
  const QString tracer = mainAttributes.value("Radiopharmaceutical").toString();
  if(name.isEmpty() == false)
    patient["full_name"] = name;
  if(id.isEmpty() == false)
    patient["identification"] = id;
  if(birthDate.isValid())
    patient["birthdate"] = birthDate.toString("yyyyMMdd");
  if(sex == "M" || sex == "F" || sex == "O")
    patient["sex"] = QString(sex == "M" ? "male__" : (sex == "F" ? "female" : "other_"));
  if(std::isfinite(weight) && weight > 0.0)
    patient["weight"] = weight;       // kg
  if(std::isfinite(halfLife) && halfLife > 0.0)
    acquisition["radionuclide_halflife"] = halfLife;   // s
  if(tracer.isEmpty() == false)
    acquisition["tracer"] = tracer;
  if(std::isfinite(dose) && dose > 0.0)
  {
    acquisition["injection_dose"] = dose;
    acquisition["dose_units"] = QString("Bq");
  }
  if(patient.isEmpty() == false)
    section["patient"] = patient;
  if(acquisition.isEmpty() == false)
    section["acquisition"] = acquisition;

  for(QJsonObject::const_iterator it = section.constBegin(); it != section.constEnd(); ++it)
  {
    // (the names of the variables libmedio writes itself are no native fields)
    const QByteArray variableName = it.key().toUtf8();
    const QJsonObject fields = it.value().toObject();
    if(variableName.isEmpty() || variableName.contains('/') || variableName == "." || variableName == mincJsonVariable ||
       variableName == "time-width" || fields.isEmpty())
      continue;
    HDF5Id variable(HDF5Id::Dataset, createMincVariable(info, variableName.constData(), "group________"));
    if(variable.isValid() == false)
      return false;
    for(QJsonObject::const_iterator field = fields.constBegin(); field != fields.constEnd(); ++field)
    {
      const QByteArray fieldName = field.key().toUtf8();
      if(fieldName.isEmpty() || fieldName == "varid" || fieldName == "vartype" || fieldName == "version")
        continue;
      // text, a number or several numbers; other values have no place in a MINC 2 file
      QVector<double> numbers;
      bool valid = field.value().isArray();
      foreach(const QJsonValue& number, field.value().toArray())
      {
        valid = valid && number.isDouble();
        numbers.append(number.toDouble());
      }
      if(field.value().isDouble())
        numbers = QVector<double>(1, field.value().toDouble());
      else if(valid == false || numbers.isEmpty())
        numbers.clear();
      if(field.value().isString() ? writeMincText(variable, fieldName.constData(), field.value().toString()) == false
                                  : (numbers.isEmpty() == false &&
                                     writeMincNumbers(variable, fieldName.constData(), numbers) == false))
        return false;
    }
  }

  QJsonObject all = mainAttributes;
  QJsonArray start, duration;
  for(int k = 0; k < volumes(); k++)
  {
    start.append(MedIOHeaderMapping::number(starts[k]));
    duration.append(MedIOHeaderMapping::number(durations[k]));
  }
  all.remove(QString::fromLatin1(mincSection));
  all[QString::fromLatin1(CMedIOHeaderDictionary::FramesKey)] = frameObjects;
  all["FrameTimesStart"] = start;
  all["FrameDuration"] = duration;
  HDF5Id variable(HDF5Id::Dataset, createMincVariable(info, mincJsonVariable, "group________"));
  return variable.isValid() &&
         writeMincText(variable, "json", QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact)));
}

// the unit of the values, the affines and the rows of the volumes
bool CHDF5FilePrivate::writeTables()
{
  const int count = volumes();
  const QVector<hsize_t> perVolume = QVector<hsize_t>() << static_cast<hsize_t>(count);

  // the unit in both notations, or none
  const QString unitsTerm = mainAttributes.value("Units").toString();
  if(ucumOfUnits(unitsTerm) != NULL &&
     (writeTextAttribute(dataset, "Units", unitsTerm) == false ||
      writeTextAttribute(dataset, "units", QString::fromLatin1(ucumOfUnits(unitsTerm))) == false))
    return false;

  bool sameGeometry = true;
  for(int i = 1; i < count; i++)
    sameGeometry = sameGeometry && sameAffine(affines.constData(), affines.constData() + i * 12);
  if(writeNumbers(file, "image/affine", H5T_IEEE_F64LE, QVector<hsize_t>() << 3 << 4, affines.mid(0, 12), "mm") == false ||
     (sameGeometry == false &&
      writeNumbers(file, "image/volumes/affine", H5T_IEEE_F64LE, QVector<hsize_t>() << static_cast<hsize_t>(count) << 3 << 4,
                   affines, "mm") == false))
    return false;

  // the index: gates and bed positions only if there are several
  const QVector<int>* const indices[] = { &frames, &gates, &beds };
  static const char* const indexNames[] = { "image/volumes/Frame", "image/volumes/Gate", "image/volumes/Bed" };
  for(int i = 0; i < 3; i++)
  {
    QVector<double> numbers;
    bool needed = (i == 0);
    foreach(int number, *indices[i])
    {
      numbers.append(number);
      needed = needed || number != (i == 1 ? 1 : 0);
    }
    if(needed && writeNumbers(file, indexNames[i], H5T_STD_I32LE, perVolume, numbers, NULL) == false)
      return false;
  }

  if(writeNumbers(file, "image/volumes/FrameTimesStart", H5T_IEEE_F64LE, perVolume, starts, "s") == false ||
     writeNumbers(file, "image/volumes/FrameDuration", H5T_IEEE_F64LE, perVolume, durations, "s") == false)
    return false;

  // the values of the frame attributes every volume has
  for(int i = 0; i < frameDatasetCount; i++)
  {
    const QString name = QString::fromLatin1(frameDatasets[i].name);
    QVector<double> numbers;
    foreach(const QJsonValue& frame, frameObjects)
    {
      const QJsonValue value = frame.toObject().value(name);
      if(value.isDouble() && std::isfinite(value.toDouble()))
        numbers.append(value.toDouble());
    }
    if(numbers.size() == count &&
       writeNumbers(file, (QByteArray("image/volumes/") + frameDatasets[i].name).constData(), H5T_IEEE_F64LE, perVolume,
                    numbers, frameDatasets[i].units) == false)
      return false;
  }

  return true;
}

// /header: the attributes of the dictionary as typed attributes, and all attributes
// incl. those of the volumes ("Frames") as JSON object
bool CHDF5FilePrivate::writeHeader()
{
  HDF5Id header(HDF5Id::Group, H5Gcreate2(file, "header", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT));
  if(header.isValid() == false)
    return false;

  for(QJsonObject::const_iterator it = mainAttributes.constBegin(); it != mainAttributes.constEnd(); ++it)
  {
    const CMedIOHeaderDictionary::Entry* entry = CMedIOHeaderDictionary::entry(it.key());
    if(entry == NULL || entry->scope != CMedIOHeaderDictionary::MainHeader ||
       CMedIOHeaderDictionary::isValid(*entry, it.value()) == false)
      continue;   // native sections, unknown keys: in the JSON object only

    const QJsonValue value = it.value();
    const QString vr = QString::fromLatin1(entry->vr);
    bool written = true;
    switch(entry->type)
    {
      case CMedIOHeaderDictionary::Number:
        if(value.isDouble())
          written = writeNumberAttribute(header, entry->keyword, value.toDouble(),
                                         vr == "IS" || vr == "US" || vr == "UL" || vr == "SS" || vr == "SL");
      break;

      case CMedIOHeaderDictionary::String:
      case CMedIOHeaderDictionary::Date:
      case CMedIOHeaderDictionary::Time:
      case CMedIOHeaderDictionary::DateTime:
        if(value.isString())
          written = writeTextAttribute(header, entry->keyword, value.toString());
      break;

      case CMedIOHeaderDictionary::Strings:
      {
        QStringList strings;
        foreach(const QJsonValue& string, value.toArray())
          strings.append(string.toString());
        if(strings.isEmpty() == false)
          written = writeTextAttribute(header, entry->keyword, strings, false);
      }
      break;

      case CMedIOHeaderDictionary::Code:
      {
        const QJsonObject code = value.toObject();
        HDF5Id group(HDF5Id::Group, code.isEmpty() ? -1 : H5Gcreate2(header, entry->keyword, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT));
        written = code.isEmpty() || group.isValid();
        for(QJsonObject::const_iterator item = code.constBegin(); written && item != code.constEnd(); ++item)
        {
          if(item.value().isString())
            written = writeTextAttribute(group, item.key().toLatin1().constData(), item.value().toString());
        }
      }
      break;
    }
    if(written == false)
      return false;
  }

  QJsonObject all = mainAttributes;
  all[QString::fromLatin1(CMedIOHeaderDictionary::FramesKey)] = frameObjects;
  const QByteArray json = QJsonDocument(all).toJson(QJsonDocument::Compact);
  const char* const text = json.constData();
  HDF5Id type(HDF5Id::Type, createTextType());
  HDF5Id space(HDF5Id::Space, H5Screate(H5S_SCALAR));
  if(type.isValid() == false || space.isValid() == false)
    return false;
  HDF5Id dataset(HDF5Id::Dataset, H5Dcreate2(header, "json", type, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT));
  return dataset.isValid() && H5Dwrite(dataset, type, H5S_ALL, H5S_ALL, H5P_DEFAULT, &text) >= 0;
}

#endif // MEDIO_HAVE_HDF5

CHDF5File::CHDF5File(const QString& fileName)
  : CMedIOData(fileName),
    m_pData(new CHDF5FilePrivate)
{
  ENTER();
  LEAVE();
}

CHDF5File::~CHDF5File()
{
  ENTER();

  close();
  delete m_pData;

  LEAVE();
}

bool CHDF5File::isOfType(const QString& fileName)
{
  ENTER();

  bool result = false;
  QFile file(fileName);
  if(file.open(QIODevice::ReadOnly))
  {
    const qint64 size = file.size();
    for(qint64 offset = 0; result == false && offset + signatureSize <= size;
        offset = (offset == 0) ? firstUserBlockSize : offset * 2)
    {
      result = file.seek(offset) && file.read(signatureSize) == QByteArray(signature, signatureSize);
    }
    file.close();
  }

  RETURN(result);
  return result;
}

CMedIOData* CHDF5File::createFromFile(const QString& fileName)
{
  ENTER();

  CMedIOData* result = isOfType(fileName) ? new CHDF5File(fileName) : NULL;

  RETURN(result);
  return result;
}

bool CHDF5File::hasSupport()
{
#ifdef MEDIO_HAVE_HDF5
  return true;
#else
  return false;
#endif
}

QString CHDF5File::libraryVersion()
{
  ENTER();

  QString result;
#ifdef MEDIO_HAVE_HDF5
  const HDF5Lock lock;
  unsigned major = 0, minor = 0, release = 0;
  if(H5get_libversion(&major, &minor, &release) >= 0)
    result = QString("%1.%2.%3").arg(major).arg(minor).arg(release);
#endif

  LEAVE();
  return result;
}

bool CHDF5File::open(QIODevice::OpenModeFlag mode)
{
  ENTER();

  close();
  m_pData->error.clear();
  bool result = false;

#ifdef MEDIO_HAVE_HDF5
  if(mode == QIODevice::WriteOnly)
  {
    {
      const HDF5Lock lock;
      result = m_pData->create(fileName(), m_pData->error);
    }
    if(result)
    {
      // The file is written by the HDF5 library under its temporary name. The QFile of
      // this object, which has the name of the new file, is not opened (that would
      // create or truncate it): only its open state is set, unbuffered and after exists()
      // has made its file engine, so that its own read and write methods fail.
      exists();
      m_pData->writing = true;
      result = QIODevice::open(QIODevice::WriteOnly | QIODevice::Unbuffered);
    }
    if(result == false)
    {
      const QString error = m_pData->error.isEmpty() ? QString("cannot open the file") : m_pData->error;
      m_pData->writing = true;   // remove the temporary file
      m_pData->failed = true;
      finish();
      m_pData->error = error;
    }
  }
  else if(mode != QIODevice::ReadOnly)
    m_pData->error = QString("HDF5 files are opened for reading or as new file for writing");
  else if(isOfType(fileName()) == false)
    m_pData->error = QString("no HDF5 file");
  else
  {
    {
      const HDF5Lock lock;
      // the HDF5 library opens the file by its name
      m_pData->file = H5Fopen(QFile::encodeName(fileName()).constData(), H5F_ACC_RDONLY, H5P_DEFAULT);
      if(m_pData->file < 0)
        m_pData->error = QString("the HDF5 library cannot open the file");
      else
        result = m_pData->read(m_pData->error);
    }

    // the QFile is opened as well: the open state of the file is that of the QFile
    if(result && QFile::open(QIODevice::ReadOnly) == false)
    {
      m_pData->error = errorString();
      result = false;
    }
    if(result == false)
    {
      const QString error = m_pData->error;
      close();
      m_pData->error = error;
    }
  }
#else
  Q_UNUSED(mode);
  m_pData->error = QString("libmedio was built without HDF5 support");
#endif

  if(result == false)
    E("%s: %s", qPrintable(fileName()), qPrintable(m_pData->error));

  RETURN(result);
  return result;
}

void CHDF5File::close()
{
  ENTER();

  finish();

  LEAVE();
}

void CHDF5File::abort()
{
  ENTER();

  // A new file is not completed: the file it is written into is removed, and an existing
  // file of its name stays as it is. That is what a file whose writing failed gets; it
  // is no error here.
  if(m_pData->writing)
  {
    m_pData->failed = true;
    m_pData->aborted = true;
    finish();
    m_pData->error = QString("writing the file was aborted");
  }
  else
    finish();

  LEAVE();
}

bool CHDF5File::finish()
{
  ENTER();
  bool result = true;
  QString error = m_pData->error;

#ifdef MEDIO_HAVE_HDF5
  const bool writing = m_pData->writing;
  const QString temporaryName = m_pData->temporaryName;
  if(writing)
  {
    // a new file is complete with its main header and at least one volume
    error.clear();
    if(m_pData->failed)
      error = QString("writing the file failed");
    else if(m_pData->headerWritten == false || m_pData->volumes() == 0)
      error = QString("no main header or no volume was written");
    result = error.isEmpty();
  }

  if(m_pData->file >= 0 || m_pData->dataset >= 0)
  {
    const HDF5Lock lock;
    if(writing && result &&
       (m_pData->layout == ITKImage ? m_pData->writeItk() == false
                                    : (m_pData->layout == MINC2Image ? m_pData->writeMinc() == false
                                       : (m_pData->writeTables() == false || m_pData->writeHeader() == false))))
    {
      error = QString("cannot write the HDF5 file");
      result = false;
    }
    if(m_pData->dataset >= 0 && H5Dclose(m_pData->dataset) < 0 && writing && result)
      result = false;
    if(m_pData->file >= 0 && H5Fclose(m_pData->file) < 0 && writing && result)
      result = false;
    if(writing && result == false && error.isEmpty())
      error = QString("cannot write the HDF5 file");
  }

  if(writing)
  {
    // the complete file gets its name, replacing an existing file, whose access rights it
    // takes; otherwise nothing is left
    if(result && MedIOFileMode::replace(fileName(), temporaryName) == false)
    {
      error = QString("cannot rename the temporary file %1 to %2").arg(temporaryName, fileName());
      result = false;
    }
    if(result == false && temporaryName.isEmpty() == false)
      QFile::remove(temporaryName);
  }
#endif

  const bool wasWriting = m_pData->writing;
  const bool aborted = m_pData->aborted;
  m_pData->clear();
  m_pData->error = error;

  // a file opened for writing has only the open state of the QFile set (see open())
  if(isOpen())
  {
    if(wasWriting)
      QIODevice::close();
    else
      QFile::close();
  }

  if(result == false && aborted == false)
  {
    m_iErrStatus = MERR_Unspecified;
    E("%s: %s", qPrintable(fileName()), qPrintable(error));
  }

  RETURN(result);
  return result;
}

CMedIOData::Format CHDF5File::dataFormat() const
{
  return CMedIOData::HDF5;
}

QString CHDF5File::openError() const
{
  return m_pData->error;
}

CHDF5File::Layout CHDF5File::layout() const
{
  return m_pData->layout;
}

bool CHDF5File::setNewFileLayout(CHDF5File::Layout layout)
{
  if(layout != MedioImage && layout != ITKImage && layout != MINC2Image)
    return false;
  m_pData->newLayout = layout;
  m_pData->newLayoutGiven = true;
  return true;
}

CHDF5File::Layout CHDF5File::newFileLayout() const
{
  return m_pData->layoutOfNewFile(fileName());
}

int CHDF5File::numVolumes() const
{
  return m_pData->volumes();
}

QList<short> CHDF5File::firstGateFrames() const
{
  QList<short> numbers;
  foreach(int volume, m_pData->firstGate)
    numbers.append(static_cast<short>(m_pData->frames[volume]));
  return numbers;
}

int CHDF5File::volumeOfFrame(short frame) const
{
  foreach(int volume, m_pData->firstGate)
  {
    if(frame == -1 || m_pData->frames[volume] == frame)
      return volume;
  }
  return -1;
}

bool CHDF5File::readMainHeader(CHDF5MainHeader*& mainHeader)
{
  ENTER();
  mainHeader = NULL;

  if(isOpen() == false || m_pData->writing || m_pData->volumes() == 0)
  {
    E("the file %s is not open for reading", qPrintable(fileName()));
    RETURN(false);
    return false;
  }

  mainHeader = new CHDF5MainHeader(this);
  mainHeader->setFormatVersion(m_pData->version);
  mainHeader->setNumVolumes(m_pData->volumes());
  mainHeader->setNumFrames(m_pData->firstGate.size());
  MedIOHeaderMapping::transfer(m_pData->mainAttributes, *mainHeader);

  RETURN(true);
  return true;
}

bool CHDF5File::readSubHeader(CHDF5FrameHeader*& frameHeader, short frame)
{
  ENTER();

  const bool result = readVolumeHeader(frameHeader, volumeOfFrame(frame));

  RETURN(result);
  return result;
}

bool CHDF5File::readVolumeHeader(CHDF5FrameHeader*& frameHeader, int volume)
{
  ENTER();
  frameHeader = NULL;

  if(isOpen() == false || m_pData->writing || volume < 0 || volume >= m_pData->volumes())
  {
    E("no volume %d in the file %s", volume, qPrintable(fileName()));
    RETURN(false);
    return false;
  }

  frameHeader = new CHDF5FrameHeader(this, static_cast<short>(m_pData->frames[volume]));
  frameHeader->setVolume(volume);
  frameHeader->setIndex(static_cast<short>(m_pData->frames[volume]), static_cast<short>(m_pData->gates[volume]),
                        static_cast<short>(m_pData->beds[volume]));
  frameHeader->setDimensions(m_pData->dimensions[0], m_pData->dimensions[1], m_pData->dimensions[2]);
  frameHeader->setDataType(m_pData->dataType);
  frameHeader->setUnits(m_pData->units);
  double m[3][4];
  for(int i = 0; i < 12; i++)
    m[i / 4][i % 4] = m_pData->affines[volume * 12 + i];
  frameHeader->setAffine(m);
  frameHeader->setTiming(m_pData->starts[volume], m_pData->durations[volume]);

  // the frame attributes: the entry of the JSON object, replaced by the values of the datasets
  QJsonObject attributes = m_pData->frameObjects.at(volume).toObject();
  attributes["ActualFrameDuration"] = static_cast<double>(qRound64(m_pData->durations[volume] * 1000.0));
  for(QMap<QString, QVector<double> >::const_iterator it = m_pData->frameValues.constBegin();
      it != m_pData->frameValues.constEnd(); ++it)
    attributes[it.key()] = MedIOHeaderMapping::number(it.value()[volume]);
  MedIOHeaderMapping::transfer(attributes, *frameHeader);

  RETURN(true);
  return true;
}

bool CHDF5File::readMatrix(QByteArray*& data, CHDF5FrameHeader*& frameHeader, short frame)
{
  ENTER();

  const bool result = readVolumeMatrix(data, frameHeader, volumeOfFrame(frame));

  RETURN(result);
  return result;
}

bool CHDF5File::readVolumeMatrix(QByteArray*& data, CHDF5FrameHeader*& frameHeader, int volume)
{
  ENTER();
  data = NULL;
  bool result = readVolumeHeader(frameHeader, volume);

#ifdef MEDIO_HAVE_HDF5
  if(result)
  {
    // the hyperslab data[volume] in the byte order and number format of this machine
    const hsize_t nz = static_cast<hsize_t>(m_pData->dimensions[2]);
    const hsize_t ny = static_cast<hsize_t>(m_pData->dimensions[1]);
    const hsize_t nx = static_cast<hsize_t>(m_pData->dimensions[0]);
    // (an ITK image of one volume has no dimension for the volumes)
    const bool volumes = (m_pData->dataRank == 4);
    const hsize_t start[4] = { volumes ? static_cast<hsize_t>(volume) : 0, 0, 0, 0 };
    const hsize_t count[4] = { volumes ? 1 : nz, volumes ? nz : ny, volumes ? ny : nx, nx };
    const hsize_t size[3] = { nz, ny, nx };
    const int bytes = static_cast<int>(nz * ny * nx) * CMedIOVolume::bytesPerVoxel(m_pData->dataType);

    data = new QByteArray(bytes, '\0');
    {
      const HDF5Lock lock;
      HDF5Id fileSpace(HDF5Id::Space, H5Dget_space(m_pData->dataset));
      HDF5Id memorySpace(HDF5Id::Space, H5Screate_simple(3, size, NULL));
      if(m_pData->layout == MINC2Image)
        result = m_pData->readMincVolume(volume, data->data());
      else
        result = fileSpace.isValid() && memorySpace.isValid() &&
                 H5Sselect_hyperslab(fileSpace, H5S_SELECT_SET, start, NULL, count, NULL) >= 0 &&
                 H5Dread(m_pData->dataset, m_pData->dataType == CMedIOVolume::Float64 ? H5T_NATIVE_DOUBLE : H5T_NATIVE_FLOAT,
                         memorySpace, fileSpace, H5P_DEFAULT, data->data()) >= 0;
    }
    if(result == false)
      E("cannot read volume %d of the file %s", volume, qPrintable(fileName()));
  }
#else
  result = false;
#endif

  if(result == false)
  {
    delete data;
    delete frameHeader;
    data = NULL;
    frameHeader = NULL;
  }

  RETURN(result);
  return result;
}

bool CHDF5File::writeMainHeader(const CHDF5MainHeader& mainHeader)
{
  ENTER();
  bool result = false;

  if(isOpen() == false || m_pData->writing == false)
    E("the file %s is not open for writing", qPrintable(fileName()));
  else if(m_pData->headerWritten)
    E("the main header of %s was written already", qPrintable(fileName()));
  else
  {
    // written when the file is closed, with the attributes of the volumes; "Frames" of the
    // main header gives the attributes of the volumes written without attributes
    m_pData->mainAttributes = mainHeader.attributes();
    m_pData->frameDefaults = m_pData->mainAttributes.take(QString::fromLatin1(CMedIOHeaderDictionary::FramesKey)).toArray();
    m_pData->headerWritten = true;
    result = true;
  }

  m_iErrStatus = result ? MERR_Ok : MERR_Unspecified;
  RETURN(result);
  return result;
}

#ifdef MEDIO_HAVE_HDF5
// why a volume cannot be written into an image of ITK or a MINC 2 file (empty if it can):
// they have the frames 1..n in this order, without gates and bed positions, and one
// geometry. The axes of a MINC 2 file have to be independent, as its dimensions are
// described by their start along their direction.
static QString imageVolumeError(const CHDF5FilePrivate& d, const double m[3][4], short frame, short gate, short bed)
{
  const bool minc = (d.layout == CHDF5File::MINC2Image);
  const QString kind = minc ? "a MINC 2 file" : "an image of ITK";
  const int count = d.volumes();
  if(gate != 1 || bed != 0)
    return QString("%1 has frames only (gate %2, bed %3)").arg(kind).arg(gate).arg(bed);
  if(frame > count + 1)
    return QString("the frames of %1 are written in their order, starting with 1 (frame %2 after %3 frames)")
           .arg(kind).arg(frame).arg(count);
  double lengths = 1.0;
  for(int axis = 0; axis < 3; axis++)
  {
    if(m[0][axis] == 0.0 && m[1][axis] == 0.0 && m[2][axis] == 0.0)
      return QString("the affine of the volume gives no direction of axis %1").arg(axis);
    lengths *= std::sqrt(m[0][axis] * m[0][axis] + m[1][axis] * m[1][axis] + m[2][axis] * m[2][axis]);
  }
  const double determinant = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
                             m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                             m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
  if(minc && std::fabs(determinant) <= 1e-9 * lengths)
    return QString("the axes of the volume are not independent of each other");
  double affine[12];
  for(int i = 0; i < 12; i++)
    affine[i] = m[i / 4][i % 4];
  if(count > 0 && sameAffine(d.affines.constData(), affine) == false)
    return QString("all frames of %1 have the same position of the voxels").arg(kind);
  return QString();
}
#endif

bool CHDF5File::writeMatrix(const QByteArray& data, const CHDF5FrameHeader& frameHeader, short frame)
{
  ENTER();
  bool result = false;

#ifdef MEDIO_HAVE_HDF5
  const CMedIOVolume::DataType type = frameHeader.dataType();
  const int nx = frameHeader.dimension(0), ny = frameHeader.dimension(1), nz = frameHeader.dimension(2);
  const qint64 bytes = static_cast<qint64>(nx) * ny * nz * CMedIOVolume::bytesPerVoxel(type);
  double m[3][4];
  frameHeader.affine(m);
  bool finite = std::isfinite(frameHeader.frameStart()) && std::isfinite(frameHeader.frameDuration());
  for(int i = 0; i < 12; i++)
    finite = finite && std::isfinite(m[i / 4][i % 4]);
  const int count = m_pData->volumes();

  // the index of the volume
  if(frame == -1)
    frame = frameHeader.frame() > 0 ? frameHeader.frame() : static_cast<short>(qMin(count + 1, static_cast<int>(maxValues)));
  const short gate = frameHeader.gate(), bed = frameHeader.bed();

  if(isOpen() == false || m_pData->writing == false || m_pData->headerWritten == false || m_pData->failed)
    E("the file %s is not open for writing, or its main header was not written", qPrintable(fileName()));
  else if((type != CMedIOVolume::Float32 && type != CMedIOVolume::Float64) || nx < 1 || ny < 1 || nz < 1 ||
          MedIOLimits::fitsByteArray(bytes) == false || data.size() != bytes)
    E("the matrix (%d bytes) is no volume of %d x %d x %d float32 or float64 values", data.size(), nx, ny, nz);
  else if(count > 0 && (type != m_pData->dataType || nx != m_pData->dimensions[0] || ny != m_pData->dimensions[1] ||
                        nz != m_pData->dimensions[2]))
    E("the volumes of an HDF5 file have the same dimensions and data type");
  else if(finite == false || frameHeader.frameDuration() < 0.0 || frame < 1 || gate < 1 || bed < 0)
    E("invalid affine, frame timing or index (frame %d, gate %d, bed %d) of the volume", frame, gate, bed);
  else if(m_pData->layout != MedioImage && imageVolumeError(*m_pData, m, frame, gate, bed).isEmpty() == false)
    E("%s", qPrintable(imageVolumeError(*m_pData, m, frame, gate, bed)));
  else
  {
    // a volume of the same frame, gate and bed position is replaced
    int volume = count;
    for(int i = 0; i < count; i++)
    {
      if(m_pData->frames[i] == frame && m_pData->gates[i] == gate && m_pData->beds[i] == bed)
        volume = i;
    }

    if(volume >= maxValues)
      E("too many volumes");
    else
    {
      {
        const HDF5Lock lock;
        if(count == 0)
        {
          m_pData->dataType = type;
          m_pData->dimensions[0] = nx;
          m_pData->dimensions[1] = ny;
          m_pData->dimensions[2] = nz;
          result = (m_pData->layout != MedioImage) || m_pData->createDataset(4);
        }
        else
          result = true;
        result = result && (m_pData->layout != MedioImage ? m_pData->writeImageVolume(volume, data)
                                                          : m_pData->writeVolume(volume, data));
      }

      if(result)
      {
        if(volume == count)
        {
          m_pData->frames.append(frame);
          m_pData->gates.append(gate);
          m_pData->beds.append(bed);
          m_pData->starts.append(0.0);
          m_pData->durations.append(0.0);
          m_pData->affines.resize((count + 1) * 12);
          m_pData->frameObjects.append(QJsonObject());
          m_pData->writtenMinimum.append(0.0);
          m_pData->writtenMaximum.append(0.0);
        }
        if(m_pData->layout == MINC2Image)
        {
          // the range of the finite values of the volume, which a MINC 2 file gives
          const qint64 voxels = static_cast<qint64>(nx) * ny * nz;
          const float* const single = reinterpret_cast<const float*>(data.constData());
          const double* const wide = reinterpret_cast<const double*>(data.constData());
          double low = 0.0, high = 0.0;
          bool any = false;
          for(qint64 i = 0; i < voxels; i++)
          {
            const double value = (type == CMedIOVolume::Float64) ? wide[i] : static_cast<double>(single[i]);
            if(std::isfinite(value) == false)
              continue;
            low = any ? qMin(low, value) : value;
            high = any ? qMax(high, value) : value;
            any = true;
          }
          m_pData->writtenMinimum[volume] = low;
          m_pData->writtenMaximum[volume] = high;
        }
        m_pData->starts[volume] = frameHeader.frameStart();
        m_pData->durations[volume] = frameHeader.frameDuration();
        for(int i = 0; i < 12; i++)
          m_pData->affines[volume * 12 + i] = m[i / 4][i % 4];
        QJsonObject attributes = frameHeader.attributes();
        if(attributes.isEmpty())
          attributes = m_pData->frameDefaults.at(volume).toObject();
        m_pData->frameObjects[volume] = attributes;
      }
      else
      {
        // the file cannot be completed anymore
        m_pData->failed = true;
        E("cannot write volume %d of the file %s", volume, qPrintable(fileName()));
      }
    }
  }
#else
  Q_UNUSED(data);
  Q_UNUSED(frameHeader);
  Q_UNUSED(frame);
#endif

  m_iErrStatus = result ? MERR_Ok : MERR_Unspecified;
  RETURN(result);
  return result;
}
