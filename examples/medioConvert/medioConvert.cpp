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

// medioConvert - converts an image file of any format libmedio reads into any format it
// writes (ECAT7, NIfTI, Philips, Interfile, HDF5, DICOM).
//
// The program is also installed under the names <source>2<target> (links to it, or
// copies where links are not available), e.g. ecat2nifti, ecat2hdf5, hdf52nifti or
// philips2ecat. The name the program is called with selects the conversion: the input
// has to be a file of the source format, and the output defaults to the input file name
// with the extension of the target format (a DICOM series: the directory with this name).
//
// ECAT7 and Philips files are converted into NIfTI and back by CNIFTIConverter (see
// CNIFTIConverter.h for the voxel values, geometry and metadata of the written file),
// with its options for NIfTI files. ecat2nifti/nifti2ecat and philips2nifti/nifti2philips
// were programs of their own before and keep their arguments and their output.
//
// All other conversions use the format independent interface of the library
// (CMedIOData), like pmedio.save() of the Python bindings and writeMedio() of the R
// package: the main header of the source in the representation of the target format,
// then every frame as volume.

#include <CDicomClient.h>
#include <CDicomFile.h>
#include <CDicomLocation.h>
#include <CHDF5File.h>
#include <CInterfileFile.h>
#include <CMedIOData.h>
#include <CMedIODataFactory.h>
#include <CMedIOHeader.h>
#include <CMedIOVolume.h>
#include <CNIFTIConverter.h>

#include <QByteArray>
#include <QFileInfo>
#include <QJsonObject>
#include <QRegularExpression>
#include <QScopedPointer>
#include <QString>
#include <QStringList>

#include <iostream>

using namespace std;

namespace {

// the formats by the names used in the program names
struct FormatName
{
  const char* name;
  CMedIOData::Format format;
  const char* extension;   // of a new file (DICOM: of the directory of a new series),
                           // NULL: the format cannot be written
};

const FormatName formatNames[] = {
  { "ecat", CMedIOData::ECAT, ".v" },
  { "nifti", CMedIOData::NIFTI, ".nii" },
  { "philips", CMedIOData::Philips, ".img" },
  { "interfile", CMedIOData::Interfile, ".hv" },
  { "hdf5", CMedIOData::HDF5, ".h5" },
  { "micropet", CMedIOData::ConcordeMicropet, NULL },
  { "dicom", CMedIOData::DICOM, ".dicom" }
};

const FormatName* formatOfName(const QString& name)
{
  for(unsigned i = 0; i < sizeof(formatNames) / sizeof(formatNames[0]); i++)
  {
    if(name == QLatin1String(formatNames[i].name))
      return &formatNames[i];
  }
  return NULL;
}

const FormatName* nameOfFormat(CMedIOData::Format format)
{
  for(unsigned i = 0; i < sizeof(formatNames) / sizeof(formatNames[0]); i++)
  {
    if(formatNames[i].format == format)
      return &formatNames[i];
  }
  return NULL;
}

// The options for images with oblique voxel axes, which set the defaults of CMedIOData
// for all files of the program: --resample[=linear|nearest] (resample them for every
// output format), --no-resample (never) and --oblique-tolerance=<voxels>. False if the
// argument is none of them; valid: false (with a message) for an invalid value.
bool obliqueOption(const QString& arg, bool& valid)
{
  valid = true;
  if(arg == "--no-resample")
  {
    CMedIOData::setDefaultObliqueHandling(CMedIOData::FailOnOblique);
    return true;
  }
  if(arg.startsWith("--oblique-tolerance="))
  {
    bool number = false;
    const double tolerance = arg.mid(20).toDouble(&number);
    valid = number && tolerance >= 0.0 && tolerance < 1e6;
    if(valid)
      CMedIOData::setDefaultObliqueTolerance(tolerance);
    else
      cerr << "Error: " << arg.toLocal8Bit().constData() << ": the tolerance is a number of voxels (0 or more)" << endl;
    return true;
  }
  if(arg != "--resample" && arg.startsWith("--resample=") == false)
    return false;

  const QString method = arg.mid(11).toLower();
  CMedIOData::setDefaultObliqueHandling(CMedIOData::ResampleAlways);
  if(arg == "--resample" || method == "linear")
    CMedIOData::setDefaultResampleInterpolation(CMedIOVolume::Trilinear);
  else if(method == "nearest")
    CMedIOData::setDefaultResampleInterpolation(CMedIOVolume::NearestNeighbor);
  else
  {
    valid = false;
    cerr << "Error: " << arg.toLocal8Bit().constData() << ": the interpolation is linear or nearest" << endl;
  }
  return true;
}

const char* const resampleHelp =
  "Images with oblique voxel axes (an affine with a rotation, e.g. of a NIfTI file):\n"
  "ECAT7, Philips and Interfile files cannot store a rotation, so such an image is\n"
  "resampled onto axes parallel to the patient axes when it is converted into them:\n"
  "its values are interpolated linearly onto a grid enclosing the image (float32;\n"
  "nifti2ecat and nifti2philips: 16 bit integers). A message tells when this is done.\n"
  "  --resample[=linear|nearest]\n"
  "                  resample such images for every output format, also NIfTI, HDF5\n"
  "                  and DICOM, with linear interpolation or the value of the closest\n"
  "                  voxel\n"
  "  --no-resample   never resample: the conversion into a format without rotation fails\n"
  "  --oblique-tolerance=<voxels>\n"
  "                  axes that are off the patient axes by at most this distance at\n"
  "                  the corners of the image are taken as the patient axes without\n"
  "                  resampling (default 0.1)\n";

const char* const dicomHelp =
  "A DICOM series is written into the directory given as output, as PET images (one\n"
  "file per slice, 16 bit integers with a scale factor per slice) with new series\n"
  "and instance UIDs. Images of another modality than PT are not written. The\n"
  "directory is created; an existing one is only replaced if it is empty or holds\n"
  "nothing but the images of one DICOM series.\n"
  "An output with the extension .dcm is one file with all images of the series as\n"
  "its frames instead (a multi-frame image: Legacy Converted Enhanced PET Image).\n";

const char* const networkHelp =
  "The input can be a series at a DICOM node of the network, e.g. a PACS, given as\n"
  "dicom://<AE title>@<host>[:<port>]/<study UID>/<series UID>: it is retrieved from the\n"
  "node and converted. An output dicom://<AE title>@<host>[:<port>] is a node the new\n"
  "DICOM series is sent to when it is complete; what the node has stored stays there.\n"
  "dicoms:// is a node that secures its connections with TLS. The environment variables\n"
  "MEDIO_DICOM_AETITLE (the AE title of this program, default LIBMEDIO),\n"
  "MEDIO_DICOM_TIMEOUT (seconds), MEDIO_DICOM_RETRIEVE (auto, get or move),\n"
  "MEDIO_DICOM_MOVE_PORT, MEDIO_DICOM_TLS_CERT, MEDIO_DICOM_TLS_KEY, MEDIO_DICOM_TLS_CA\n"
  "and MEDIO_DICOM_TLS_VERIFY (auto, peer or none) set what the transfer needs; see\n"
  "medioDicom for queries and the other services.";

QByteArray local(const QString& text)
{
  return text.toLocal8Bit();
}

// the name the program is called with, without directory, version suffix (-4.0.0)
// and extension (.exe)
QString programName(const char* argv0)
{
  QString name = QString::fromLocal8Bit(argv0);
  name = name.mid(qMax(name.lastIndexOf('/'), name.lastIndexOf('\\')) + 1).toLower();
  if(name.endsWith(".exe"))
    name.chop(4);
  name.remove(QRegularExpression("-[0-9]+(\\.[0-9a-z]+)*$"));
  return name;
}

// the layout of a new HDF5 file (--layout)
CHDF5File::Layout newFileLayout = CHDF5File::MedioImage;
bool layoutGiven = false;

// the pixel data of a new DICOM series or multi-frame image is compressed (--compress)
bool compressGiven = false;

// the option --compress or --compress=rle: 0 if the argument is another one, 1 if it was
// taken, -1 after an error (RLE Lossless is the compression DICOM files are written with)
int compressOption(const QString& arg)
{
  if(arg != "--compress" && arg.startsWith("--compress=") == false)
    return 0;
  if(arg != "--compress" && arg.mid(11).toLower() != "rle")
  {
    cerr << "Error: '" << local(arg.mid(11)).constData() << "' is no compression of DICOM files (rle)" << endl;
    return -1;
  }
  compressGiven = true;
  return 1;
}

// false and a message if --compress was given for a file that is no DICOM file
bool compressFits(CMedIOData::Format target)
{
  if(compressGiven && target != CMedIOData::DICOM)
  {
    cerr << "Error: the option --compress is for DICOM series and multi-frame images only" << endl;
    return false;
  }
  return true;
}

// the option --layout <medio|itk|minc> or --layout=<medio|itk|minc> at argv[i]: 0 if the argument
// is another one, 1 if the layout was taken (i is at its last argument), -1 after an error
int layoutOption(int argc, char* argv[], int& i)
{
  const QString arg = QString::fromLocal8Bit(argv[i]);
  if(arg != "--layout" && arg.startsWith("--layout=") == false)
    return 0;

  QString value = arg.mid(9);
  if(arg == "--layout")
  {
    if(i + 1 >= argc)
    {
      cerr << "Error: --layout needs a layout (medio, itk, minc)" << endl;
      return -1;
    }
    value = QString::fromLocal8Bit(argv[++i]);
  }
  if(value.toLower() != "medio" && value.toLower() != "itk" && value.toLower() != "minc")
  {
    cerr << "Error: '" << local(value).constData() << "' is no layout of HDF5 files (medio, itk, minc)" << endl;
    return -1;
  }
  newFileLayout = (value.toLower() == "itk") ? CHDF5File::ITKImage
                                             : (value.toLower() == "minc" ? CHDF5File::MINC2Image : CHDF5File::MedioImage);
  layoutGiven = true;
  return 1;
}

// false and a message if --layout was given for a file that is no HDF5 file
bool layoutFits(CMedIOData::Format target)
{
  if(layoutGiven && target != CMedIOData::HDF5)
  {
    cerr << "Error: the option --layout is for HDF5 files only" << endl;
    return false;
  }
  return true;
}

void usage(const char* name)
{
  cout << "Usage: " << name << " [options] <input> <output>" << endl
       << endl
       << "Converts an image file of any format libmedio reads (ECAT7, NIfTI, Philips," << endl
       << "Interfile, microPET, HDF5, DICOM) into another format. A DICOM series is given" << endl
       << "as its directory or as one of its files." << endl
       << endl
       << "Options:" << endl
       << "  -f, --format <format>  format of the output: ecat, nifti, philips, interfile," << endl
       << "                         hdf5 or dicom. Default: the format of the output file" << endl
       << "                         name (.v, .nii, .nii.gz, .hdr, .img, .syn, .hv, .h5," << endl
       << "                         .hdf5, .hdf, .mnc; .dcm: a DICOM multi-frame image);" << endl
       << "                         a DICOM series needs --format dicom" << endl
       << "      --layout <layout>  layout of an HDF5 file: medio (MEDIO-IMAGE, the layout of" << endl
       << "                         libmedio, default), itk (an image as ITK reads and" << endl
       << "                         writes it) or minc (a MINC 2 file, default for .mnc)" << endl
       << "      --compress         compress the pixel data of a DICOM series or multi-frame" << endl
       << "                         image with RLE Lossless, which changes no value" << endl
       << "  -h, --help             show this help" << endl
       << endl
       << resampleHelp
       << endl
       << "Options for ECAT7 and Philips files converted into NIfTI:" << endl
       << "  -2              write NIfTI-2 instead of NIfTI-1" << endl
       << "  --float         always write float32 values (Bq/ml), also for static data" << endl
       << "  --sidecar       also write the metadata as JSON sidecar file (<output>.json)" << endl
       << "  --no-extension  do not store the metadata as header extensions (DICOM, JSON)" << endl
       << endl
       << "An existing output file is replaced. HDF5 files can only be read and written if" << endl
       << "libmedio was built with HDF5 support"
       << (CHDF5File::hasSupport() ? " (this one was)." : " (this one was not).") << endl
       << endl
       << dicomHelp
       << endl
       << networkHelp << " The network needs libmedio built with" << endl
       << "network support" << (CDicomClient::hasSupport() ? " (this build has it)." : " (this build has none).") << endl
       << endl
       << "Called as <source>2<target>, e.g. ecat2nifti, ecat2hdf5 or hdf52nifti, the program" << endl
       << "converts files of the source format into the target format, see" << endl
       << "<source>2<target> --help." << endl;
}

void usageOfAlias(const char* name, const FormatName& source, const FormatName& target)
{
  const bool hdf5 = (target.format == CMedIOData::HDF5);
  const bool dicom = (target.format == CMedIOData::DICOM);
  cout << "Usage: " << name << (hdf5 ? " [--layout medio|itk|minc]" : "") << (dicom ? " [--compress]" : "")
       << " [options] <input> [output]" << endl
       << endl
       << "Converts an image file of the format " << source.name << " into the format " << target.name << "." << endl;
  if(dicom)
  {
    cout << "The output is the directory of the new series, or a file with the extension" << endl
         << ".dcm. It defaults to the input file name with the extension " << target.extension << "." << endl
         << endl
         << dicomHelp;
  }
  else
  {
    cout << "The output defaults to the input file name with the extension " << target.extension << "; an" << endl
         << "existing output file is replaced." << endl;
  }
  if(source.format == CMedIOData::DICOM)
  {
    cout << "The input is the directory of a DICOM series or one of its files; the files of" << endl
         << "the series are those of the directory with the same series instance UID." << endl;
  }
  if(hdf5)
  {
    cout << "--layout itk writes an image as ITK reads and writes it, --layout minc a MINC 2" << endl
         << "file (with the extension .mnc) instead of the layout of libmedio (medio, the" << endl
         << "default)." << endl;
  }
  cout << endl
       << resampleHelp
       << endl
       << "The program is medioConvert under another name, see medioConvert --help." << endl;
}

// the file name without its extension (.nii.gz and the like: without both); a directory
// (a DICOM series) without the separators at its end
QString withoutExtension(const QString& fileName)
{
  QString name = fileName;
  if(QFileInfo(name).isDir())
  {
    while(name.size() > 1 && (name.endsWith('/') || name.endsWith('\\')))
      name.chop(1);
    return name;
  }
  if(name.endsWith(".gz", Qt::CaseInsensitive))
    name.chop(3);
  const int dot = name.lastIndexOf('.');
  if(dot > qMax(name.lastIndexOf('/'), name.lastIndexOf('\\')) + 1)
    name.truncate(dot);
  return name;
}

// an option of CNIFTIConverter for NIfTI files written from ECAT7 and Philips files;
// false if the argument is none
bool niftiOption(const QString& arg, CNIFTIConverter::Options& options)
{
  if(arg == "-2")
    options.niftiVersion = 2;
  else if(arg == "--float" || arg == "--normalize")
    options.floatData = true;
  else if(arg == "--sidecar")
    options.jsonSidecar = true;
  else if(arg == "--no-extension")
    options.jsonExtension = false;
  else
    return false;
  return true;
}

// ecat2nifti, philips2nifti
void usageToNifti(const char* name, bool philips)
{
  cout << "Usage: " << name << " [options] " << (philips ? "<input.img|input.syn>" : "<input.v>")
       << " [output.nii|.nii.gz|.hdr|.hdr.gz]" << endl
       << endl
       << "Options:" << endl
       << "  -2              write NIfTI-2 instead of NIfTI-1" << endl
       << "  --float         always write float32 values (Bq/ml), also for static data" << endl
       << "  --sidecar       also write the metadata as JSON sidecar file (<output>.json)" << endl
       << "  --no-extension  do not store the metadata as header extensions (DICOM, JSON)" << endl
       << endl
       << "The output defaults to the input file name with the extension .nii. An output" << endl
       << "name ending with .hdr/.img (.hdr.gz/.img.gz) writes a NIfTI header/image pair." << endl
       << endl
       << (philips ? "Called as nifti2philips, the program converts NIfTI into Philips files."
                   : "Called as nifti2ecat, the program converts NIfTI into ECAT7 files.") << endl
       << "The program is medioConvert under another name, see medioConvert --help." << endl;
}

int toNifti(int argc, char* argv[], bool philips)
{
  CNIFTIConverter::Options options;
  QString input;
  QString output;

  for(int i = 1; i < argc; i++)
  {
    const QString arg = QString::fromLocal8Bit(argv[i]);

    if(niftiOption(arg, options))
      continue;
    if(arg == "-h" || arg == "--help")
    {
      usageToNifti(argv[0], philips);
      return 0;
    }
    if(arg.startsWith("-"))
    {
      cerr << "Error: unknown option " << argv[i] << endl;
      usageToNifti(argv[0], philips);
      return 1;
    }
    if(input.isEmpty())
      input = arg;
    else if(output.isEmpty())
      output = arg;
    else
    {
      usageToNifti(argv[0], philips);
      return 1;
    }
  }

  if(input.isEmpty())
  {
    usageToNifti(argv[0], philips);
    return 1;
  }

  if(output.isEmpty())
  {
    output = input;
    const int dot = output.lastIndexOf('.');
    if(dot > output.lastIndexOf('/'))
      output.truncate(dot);
    output += ".nii";
  }

  QString error;
  const bool result = philips ? CNIFTIConverter::philipsToNifti(input, output, options, &error)
                              : CNIFTIConverter::ecatToNifti(input, output, options, &error);
  if(result == false)
  {
    cerr << "Error: " << local(error).constData() << endl;
    return 1;
  }

  cout << local(input).constData() << " -> " << local(output).constData() << endl;
  return 0;
}

// nifti2ecat, nifti2philips
void usageFromNifti(const char* name, bool philips)
{
  cout << "Usage: " << name << " [options] <input.nii|.nii.gz|.hdr|.img|.hdr.gz|.img.gz> "
       << (philips ? "[output.img|output.syn]" : "[output.v]") << endl
       << endl
       << "The " << (philips ? "" : "ECAT7 ") << "metadata (patient, isotope, frame timing, ...) is restored from the" << endl
       << "JSON header extension of the input file or from a JSON sidecar file next to it;" << endl
       << "values missing there are taken from a DICOM header extension (e.g. the frame" << endl
       << "timing of PMOD) and, for files written by PMOD, from descrip." << endl;
  if(philips)
  {
    cout << "An output name ending with .syn writes a Syntegra file, any other name an image" << endl
         << "file. The output defaults to the input file name with the extension .img (for an" << endl
         << "input header/image pair: <name>.philips.img, so that the NIfTI image file is kept)." << endl;
  }
  else
    cout << "The output defaults to the input file name with the extension .v." << endl;
  cout << endl
       << resampleHelp
       << endl
       << (philips ? "Called as philips2nifti, the program converts Philips into NIfTI files."
                   : "Called as ecat2nifti, the program converts ECAT7 into NIfTI files.") << endl
       << "The program is medioConvert under another name, see medioConvert --help." << endl;
}

void noteResampling(const QString& input, CMedIOData::Format target);

int fromNifti(int argc, char* argv[], bool philips)
{
  // the options for oblique images in front of the files
  bool valid = true;
  while(argc > 1 && obliqueOption(QString::fromLocal8Bit(argv[1]), valid))
  {
    if(valid == false)
      return 1;
    argc--;
    argv[1] = argv[0];
    argv++;
  }

  if(argc < 2 || argc > 3 || QString(argv[1]).startsWith("-"))
  {
    usageFromNifti(argv[0], philips);
    return (argc == 2 && (QString(argv[1]) == "-h" || QString(argv[1]) == "--help")) ? 0 : 1;
  }

  const QString input = QString::fromLocal8Bit(argv[1]);
  QString output = (argc == 3) ? QString::fromLocal8Bit(argv[2]) : QString();

  if(output.isEmpty())
  {
    output = input;
    if(output.endsWith(".gz", Qt::CaseInsensitive))
      output.chop(3);
    const int dot = output.lastIndexOf('.');
    const QString extension = (dot > output.lastIndexOf('/')) ? output.mid(dot).toLower() : QString();
    if(dot > output.lastIndexOf('/'))
      output.truncate(dot);
    // do not overwrite the image file of a NIfTI header/image pair
    if(philips)
      output += (extension == ".hdr" || extension == ".img") ? ".philips.img" : ".img";
    else
      output += ".v";
  }

  noteResampling(input, philips ? CMedIOData::Philips : CMedIOData::ECAT);

  QString error;
  const bool result = philips ? CNIFTIConverter::niftiToPhilips(input, output, &error)
                              : CNIFTIConverter::niftiToEcat(input, output, &error);
  if(result == false)
  {
    cerr << "Error: " << local(error).constData() << endl;
    return 1;
  }

  cout << local(input).constData() << " -> " << local(output).constData() << endl;
  return 0;
}

// true if the two names are the same file (which does not have to exist)
bool sameFile(const QString& a, const QString& b)
{
  const QFileInfo first(a), second(b);
  if(first.exists() && second.exists())
    return first.canonicalFilePath() == second.canonicalFilePath();
  return first.absoluteFilePath() == second.absoluteFilePath();
}

// how far the voxel axes of the first frame of an image file are off the patient axes
// (CMedIOVolume::obliqueDeviation()), 0 if they are not oblique or the file cannot be read
double obliqueDeviation(const QString& input)
{
  QScopedPointer<CMedIOData> in(QFileInfo::exists(input) ? CMedIODataFactory::create(input) : NULL);
  if(in.isNull() || in->open(QIODevice::ReadOnly) == false || in->frameNumbers().isEmpty())
    return 0.0;

  // (the frame as it is in the file)
  in->setObliqueHandling(CMedIOData::ResampleIfNeeded);
  CMedIOVolume volume;
  return (in->readVolume(volume, in->frameNumbers().first()) && volume.hasObliqueAxes()) ? volume.obliqueDeviation() : 0.0;
}

// true if the conversion of the image into the format resamples it
bool isResampled(const QString& input, CMedIOData::Format target)
{
  const CMedIOData::ObliqueHandling handling = CMedIOData::defaultObliqueHandling();
  const bool rotation = (target == CMedIOData::NIFTI || target == CMedIOData::HDF5 || target == CMedIOData::DICOM);
  return (handling == CMedIOData::ResampleAlways || (handling == CMedIOData::ResampleIfNeeded && rotation == false)) &&
         obliqueDeviation(input) > CMedIOData::defaultObliqueTolerance();
}

// tell that the image is resampled by the conversion; source: where the image is read
// from, if that is not the input (the directory a series of a node was retrieved into)
void noteResampling(const QString& input, CMedIOData::Format target, const QString& source)
{
  if(isResampled(source, target))
  {
    cout << "Note: '" << local(input).constData() << "' has oblique voxel axes: the image is resampled onto the "
         << "patient axes ("
         << (CMedIOData::defaultResampleInterpolation() == CMedIOVolume::NearestNeighbor ? "nearest neighbour" : "linear interpolation")
         << ")" << endl;
  }
}

void noteResampling(const QString& input, CMedIOData::Format target)
{
  noteResampling(input, target, input);
}

// true if the name is no file but the location of a series or of a node of the network
bool isLocation(const QString& name)
{
  return CDicomLocation::isLocation(name);
}

// convert the file; false and the reason if that fails (no output file is left behind)
bool convert(const QString& input, const QString& output, CMedIOData::Format format, QString& error)
{
  if(isLocation(input) == false && QFileInfo::exists(input) == false)
  {
    error = QString("'%1' does not exist").arg(input);
    return false;
  }

  QScopedPointer<CMedIOData> in(CMedIODataFactory::create(input));
  if(in.isNull())
  {
    error = QString("'%1' is not a supported image file").arg(input);
    return false;
  }
  if(in->open(QIODevice::ReadOnly) == false)
  {
    CHDF5File* hdf5 = (in->dataFormat() == CMedIOData::HDF5) ? static_cast<CHDF5File*>(in.data()) : NULL;
    // Interfile: compressed data that cannot be read
    CInterfileFile* interfile =
        (in->dataFormat() == CMedIOData::Interfile) ? static_cast<CInterfileFile*>(in.data()) : NULL;
    // DICOM: e.g. several series in the directory, missing slices, compressed pixel data
    CDicomFile* dicom = (in->dataFormat() == CMedIOData::DICOM) ? static_cast<CDicomFile*>(in.data()) : NULL;
    if(hdf5)
      error = QString("'%1' is an HDF5 file: %2").arg(input, hdf5->openError());
    else if(dicom && dicom->isRemote() && dicom->openError().isEmpty() == false)
      error = QString("unable to retrieve '%1': %2").arg(input, dicom->openError());
    else if(dicom && dicom->openError().isEmpty() == false)
      error = QString("'%1' is a DICOM series: %2").arg(input, dicom->openError());
    else if(interfile && interfile->openError().isEmpty() == false)
      error = QString("'%1' is an Interfile file: %2").arg(input, interfile->openError());
    else
      error = QString("unable to open '%1'").arg(input);
    return false;
  }

  // (a series of a node was retrieved into a directory, where it can be looked at again)
  const QString source = (in->dataFormat() == CMedIOData::DICOM && static_cast<CDicomFile*>(in.data())->isRemote())
                         ? static_cast<CDicomFile*>(in.data())->localDirectory() : input;

  if(isLocation(output) && format != CMedIOData::Unknown && format != CMedIOData::DICOM)
  {
    error = QString("'%1' is a DICOM node, which takes DICOM series only").arg(output);
    return false;
  }
  QScopedPointer<CMedIOData> out(CMedIODataFactory::createForWriting(output, format));
  if(out.isNull())
  {
    error = QString("files of the format of '%1' cannot be written").arg(output);
    return false;
  }
  // (without --layout the file name decides: .mnc is a MINC 2 file)
  if(out->dataFormat() == CMedIOData::HDF5 && layoutGiven)
    static_cast<CHDF5File*>(out.data())->setNewFileLayout(newFileLayout);
  if(out->dataFormat() == CMedIOData::DICOM && compressGiven)
    static_cast<CDicomFile*>(out.data())->setCompression(CDicomFile::RLELossless);

  // the output must not be one of the files of the input (e.g. the data file .v of an
  // Interfile header .hv), and a new DICOM series, which replaces its directory, not be
  // written into the directory of the input
  const bool series = (out->dataFormat() == CMedIOData::DICOM);
  foreach(const QString& written, out->fileNames())
  {
    foreach(const QString& read, in->fileNames())
    {
      if(sameFile(written, read))
      {
        error = QString("the output '%1' is a file of the input").arg(written);
        return false;
      }
      if(series && sameFile(written, QFileInfo(read).absolutePath()))
      {
        error = QString("the output '%1' is the directory of the input").arg(written);
        return false;
      }
    }
  }

  const QList<short> frames = in->frameNumbers();
  if(frames.isEmpty())
  {
    error = QString("'%1' has no image frames").arg(input);
    return false;
  }

  // oblique voxel axes that are not to be resampled: no output in a format that cannot
  // store them (the library brings them onto the patient axes otherwise, see
  // CMedIOData::setObliqueHandling())
  const CMedIOData::Format target = out->dataFormat();
  if(CMedIOData::defaultObliqueHandling() == CMedIOData::FailOnOblique &&
     (target == CMedIOData::ECAT || target == CMedIOData::Philips || target == CMedIOData::Interfile) &&
     obliqueDeviation(source) > CMedIOData::defaultObliqueTolerance())
  {
    error = QString("'%1' has oblique voxel axes (an affine with a rotation), which %2 files cannot store: "
                    "write a NIfTI or HDF5 file or a DICOM series, or let the image be resampled (without --no-resample)")
            .arg(input, nameOfFormat(target) ? nameOfFormat(target)->name : "these");
    return false;
  }
  noteResampling(input, target, source);

  // the main header of the input in the representation of the output format
  CMedIOHeader* header = NULL;
  if(in->readMainHeader(header, target) == false || header == NULL)
  {
    delete header;
    error = QString("unable to convert the main header of '%1'").arg(input);
    return false;
  }
  const QScopedPointer<CMedIOHeader> mainHeader(header);

  CHDF5File* const hdf5 = (out->dataFormat() == CMedIOData::HDF5) ? static_cast<CHDF5File*>(out.data()) : NULL;
  CDicomFile* const dicom = series ? static_cast<CDicomFile*>(out.data()) : NULL;
  if(out->open(QIODevice::WriteOnly) == false)
  {
    error = hdf5 ? QString("unable to create '%1': %2").arg(output, hdf5->openError())
                 : (dicom ? QString("unable to create '%1': %2").arg(output, dicom->openError())
                          : QString("unable to create '%1'").arg(output));
    return false;
  }

  // (a DICOM series tells why it cannot be written, e.g. images of another modality than PT)
  bool result = out->writeMainHeader(*mainHeader);
  if(result == false)
    error = QString("unable to write the main header of '%1'").arg(output) +
            (dicom && dicom->openError().isEmpty() == false ? ": " + dicom->openError() : QString());

  // every frame as volume (values, positions of the voxels, frame timing), numbered 1..n
  for(int k = 0; result && k < frames.size(); k++)
  {
    CMedIOVolume volume;
    if(in->readVolume(volume, frames[k]) == false)
    {
      error = QString("unable to read frame %1 of '%2'").arg(frames[k]).arg(input);
      result = false;
    }
    else if(out->writeVolume(volume, static_cast<short>(k + 1)) == false)
    {
      error = QString("unable to write frame %1 into '%2'").arg(k + 1).arg(output) +
              (dicom && dicom->openError().isEmpty() == false ? ": " + dicom->openError() : QString());
      result = false;
    }
  }

  // A conversion that failed leaves nothing of the new file, whatever was written of it
  // (CMedIOData::abort()): an HDF5 file or a DICOM series with a part of the frames
  // would be complete otherwise.
  if(result == false)
    out->abort();

  if(hdf5 != NULL)
  {
    // an HDF5 file gets its name when it is complete; otherwise there is no new file,
    // and an existing one is left as it is
    if(result && hdf5->finish() == false)
    {
      error = QString("unable to complete '%1': %2").arg(output, hdf5->openError());
      result = false;
    }
    hdf5->close();
  }
  else if(dicom != NULL)
  {
    // a DICOM series gets its directory when it is complete; otherwise there is no new
    // directory, and an existing one is left as it is (a series without all of its
    // frames is not completed)
    // (a series for a node is sent to it now)
    if(result && dicom->finish() == false)
    {
      error = dicom->isRemote() ? QString("unable to send the series to '%1': %2").arg(output, dicom->openError())
                                : QString("unable to complete '%1': %2").arg(output, dicom->openError());
      result = false;
    }
    dicom->close();
  }
  else
    out->close();

  return result;
}

int run(const QString& input, const QString& output, CMedIOData::Format format)
{
  QString error;
  if(convert(input, output, format, error) == false)
  {
    cerr << "Error: " << local(error).constData() << endl;
    return 1;
  }

  cout << local(input).constData() << " -> " << local(output).constData() << endl;
  return 0;
}

// medioConvert: ECAT7 and Philips files into NIfTI and back as ecat2nifti, nifti2ecat,
// philips2nifti and nifti2philips convert them, everything else as volumes
int runAny(const QString& input, const QString& output, CMedIOData::Format format,
           const CNIFTIConverter::Options& options, bool hasOptions)
{
  const CMedIOData::Format source = (isLocation(input) || QFileInfo::exists(input)) ? CMedIODataFactory::identify(input)
                                                                                    : CMedIOData::Unknown;
  const CMedIOData::Format target = (format != CMedIOData::Unknown) ? format : CMedIODataFactory::formatOfFileName(output);
  const bool toNifti = (target == CMedIOData::NIFTI && (source == CMedIOData::ECAT || source == CMedIOData::Philips));
  const bool fromNifti = (source == CMedIOData::NIFTI && (target == CMedIOData::ECAT || target == CMedIOData::Philips));

  if(layoutFits(target) == false || compressFits(target) == false)
    return 1;
  if(hasOptions && toNifti == false)
  {
    cerr << "Error: the options -2, --float, --sidecar and --no-extension are for ECAT7 and "
         << "Philips files converted into NIfTI only" << endl;
    return 1;
  }
  if(toNifti == false && fromNifti == false)
    return run(input, output, format);

  QString error;
  bool result = false;
  if(sameFile(input, output))
    error = QString("the output '%1' is a file of the input").arg(output);
  else if(toNifti)
    result = (source == CMedIOData::ECAT) ? CNIFTIConverter::ecatToNifti(input, output, options, &error)
                                          : CNIFTIConverter::philipsToNifti(input, output, options, &error);
  else
  {
    noteResampling(input, target);
    result = (target == CMedIOData::ECAT) ? CNIFTIConverter::niftiToEcat(input, output, &error)
                                          : CNIFTIConverter::niftiToPhilips(input, output, &error);
  }
  if(result == false)
  {
    cerr << "Error: " << local(error).constData() << endl;
    return 1;
  }

  cout << local(input).constData() << " -> " << local(output).constData() << endl;
  return 0;
}

// called as <source>2<target>
int runAlias(int argc, char* argv[], const FormatName& source, const FormatName& target)
{
  QStringList files;
  for(int i = 1; i < argc; i++)
  {
    const QString arg = QString::fromLocal8Bit(argv[i]);
    if(arg == "-h" || arg == "--help")
    {
      usageOfAlias(argv[0], source, target);
      return 0;
    }
    bool valid = true;
    if(obliqueOption(arg, valid))
    {
      if(valid == false)
        return 1;
      continue;
    }
    const int layout = layoutOption(argc, argv, i);
    if(layout < 0 || (layout > 0 && layoutFits(target.format) == false))
      return 1;
    if(layout > 0)
      continue;
    const int compress = compressOption(arg);
    if(compress < 0 || (compress > 0 && compressFits(target.format) == false))
      return 1;
    if(compress > 0)
      continue;
    if(arg.startsWith("-"))
    {
      cerr << "Error: unknown option " << argv[i] << endl;
      usageOfAlias(argv[0], source, target);
      return 1;
    }
    files << arg;
  }
  if(files.isEmpty() || files.size() > 2)
  {
    usageOfAlias(argv[0], source, target);
    return 1;
  }

  // the input has to be a file of the source format
  const QString input = files[0];
  if(isLocation(input) || QFileInfo::exists(input))
  {
    const CMedIOData::Format found = CMedIODataFactory::identify(input);
    if(found != source.format)
    {
      const FormatName* name = nameOfFormat(found);
      cerr << "Error: '" << local(input).constData() << "' is no " << source.name << " file";
      if(name != NULL)
        cerr << " (it is a " << name->name << " file)";
      cerr << endl;
      return 1;
    }
  }

  if(isLocation(input) && files.size() != 2)
  {
    cerr << "Error: the series of a node needs the name of the output" << endl;
    return 1;
  }

  // (a MINC 2 file has the extension .mnc)
  const char* const extension = (layoutGiven && newFileLayout == CHDF5File::MINC2Image) ? ".mnc" : target.extension;
  const QString output = (files.size() == 2) ? files[1] : withoutExtension(input) + extension;
  return run(input, output, target.format);
}

} // namespace

int main(int argc, char* argv[])
{
  // <source>2<target>: the conversion of the name
  const QString name = programName(argv[0]);
  const int separator = name.indexOf('2', 1);
  if(separator > 0)
  {
    // hdf52nifti: the first '2' after the name of the source
    const FormatName* source = formatOfName(name.left(separator));
    const FormatName* target = formatOfName(name.mid(separator + 1));
    if(source == NULL && name.startsWith("hdf52"))
    {
      source = formatOfName("hdf5");
      target = formatOfName(name.mid(5));
    }
    if(source != NULL && target != NULL && target->extension != NULL && source != target)
    {
      // the names of the former programs, with their arguments
      const bool philips = (source->format == CMedIOData::Philips || target->format == CMedIOData::Philips);
      if(target->format == CMedIOData::NIFTI && (source->format == CMedIOData::ECAT || philips))
        return toNifti(argc, argv, philips);
      if(source->format == CMedIOData::NIFTI && (target->format == CMedIOData::ECAT || philips))
        return fromNifti(argc, argv, philips);
      return runAlias(argc, argv, *source, *target);
    }
  }

  CMedIOData::Format format = CMedIOData::Unknown;
  CNIFTIConverter::Options options;
  bool hasOptions = false;
  QStringList files;
  for(int i = 1; i < argc; i++)
  {
    const QString arg = QString::fromLocal8Bit(argv[i]);
    if(niftiOption(arg, options))
    {
      hasOptions = true;
      continue;
    }
    bool valid = true;
    if(obliqueOption(arg, valid))
    {
      if(valid == false)
        return 1;
      continue;
    }
    if(arg == "-h" || arg == "--help")
    {
      usage(argv[0]);
      return 0;
    }
    if(arg == "-f" || arg == "--format" || arg.startsWith("--format="))
    {
      QString value = arg.startsWith("--format=") ? arg.mid(9) : QString();
      if(arg.startsWith("--format=") == false)
      {
        if(i + 1 >= argc)
        {
          cerr << "Error: " << argv[i] << " needs a format" << endl;
          return 1;
        }
        value = QString::fromLocal8Bit(argv[++i]);
      }
      const FormatName* given = formatOfName(value.toLower());
      if(given == NULL || given->extension == NULL)
      {
        cerr << "Error: '" << local(value).constData() << "' is no format to write (ecat, nifti, philips, "
             << "interfile, hdf5, dicom)" << endl;
        return 1;
      }
      format = given->format;
    }
    else if(arg == "--layout" || arg.startsWith("--layout="))
    {
      if(layoutOption(argc, argv, i) < 0)
        return 1;
    }
    else if(arg == "--compress" || arg.startsWith("--compress="))
    {
      if(compressOption(arg) < 0)
        return 1;
    }
    else if(arg.startsWith("-"))
    {
      cerr << "Error: unknown option " << argv[i] << endl;
      usage(argv[0]);
      return 1;
    }
    else
      files << arg;
  }

  if(files.size() != 2)
  {
    usage(argv[0]);
    return 1;
  }

  if(format == CMedIOData::Unknown && CMedIODataFactory::formatOfFileName(files[1]) == CMedIOData::Unknown)
  {
    cerr << "Error: unknown file format of '" << local(files[1]).constData()
         << "' (.v: ECAT7, .nii/.nii.gz/.hdr: NIfTI, .img/.syn: Philips, .hv: Interfile, "
         << ".h5/.hdf5/.hdf: HDF5, .mnc: MINC 2, .dcm: DICOM multi-frame image); give it with --format "
         << "(a DICOM series: --format dicom)" << endl;
    return 1;
  }

  return runAny(files[0], files[1], format, options, hasOptions);
}
