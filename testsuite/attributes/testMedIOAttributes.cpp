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


// Tests of the format independent header attributes (CMedIOHeaderDictionary, CMedIOHeader::attributes()).
//
// The dictionary of the attributes is compared with the DICOM data
// dictionary of pydicom (data/dicom_dictionary.json, written by
// data/generate_dictionary.py).

#include <CMedIOHeaderDictionary.h>
#include <CMedIOHeader.h>
#include <CECAT7SubHeaderNorm.h>
#include <CECATFile.h>
#include <CMedIODataFactory.h>
#include <CECAT7MainHeader.h>
#include <CECAT7SubHeaderImage.h>
#include <CMedIOVolume.h>
#include <CPhilipsFile.h>
#include <CPhilipsMainHeader.h>
#include <CPhilipsSubHeader.h>
#include <CConcordeImage.h>
#include <CDicomMainHeader.h>
#include <CNIFTIFile.h>
#include <CNIFTIMainHeader.h>
#include <CNIFTI1MainHeader.h>
#include <CNIFTI2MainHeader.h>
#include <CConcordeMainHeader.h>
#include <CConcordeFrameHeader.h>
#include <CMedIOHeaderMapping.h>
#include <CInterfileFile.h>
#include <CNIFTIConverter.h>

#include "MedIOTestData.h"
#include "MedIOTestTimeZone.h"

#include <QtTest/QtTest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#ifndef NIFTI_TEST_DATA_DIR
#error "NIFTI_TEST_DATA_DIR has to be defined"
#endif

#ifndef ATTRIBUTES_TEST_DATA_DIR
#error "ATTRIBUTES_TEST_DATA_DIR has to be defined"
#endif

//---------------------------------------------------------------------------------------------
// helpers

// expected values of a test data file (<file>.json, see testsuite/data)
static QJsonObject expectedValues(const QString& file)
{
  QString error;
  return medioReadJson(medioTestDataDir() + "/" + file + ".json", &error);
}

// true if the attributes of actual are the expected ones (numbers with a
// relative tolerance); keys: all attributes, or the given ones
static bool sameAttributes(const QJsonObject& actual, const QJsonObject& expected,
                         QString* message, QStringList keys = QStringList())
{
  if(keys.isEmpty()) {
    foreach(const CMedIOHeaderDictionary::Entry* k, CMedIOHeaderDictionary::entries())
      keys.append(QString::fromLatin1(k->keyword));
  }

  foreach(const QString& key, keys) {
    const QJsonValue a = actual.value(key);
    const QJsonValue e = expected.value(key);
    bool same = (a == e);
    if(a.isDouble() && e.isDouble())
      same = qAbs(a.toDouble() - e.toDouble()) <= 1e-9 * qMax(qAbs(e.toDouble()), 1.0);
    if(same == false) {
      if(message)
        *message = QString("%1: %2 instead of %3").arg(key)
                     .arg(QString(QJsonDocument(QJsonObject{{"v", a}}).toJson(QJsonDocument::Compact)))
                     .arg(QString(QJsonDocument(QJsonObject{{"v", e}}).toJson(QJsonDocument::Compact)));
      return false;
    }
  }
  return true;
}

#define COMPARE_ATTRIBUTES(actual, expected, ...) \
  do { QString message; \
       QVERIFY2(sameAttributes(actual, expected, &message, ##__VA_ARGS__), qPrintable(message)); } while(0)

//=============================================================================================

class TestMedIOAttributes : public QObject
{
  Q_OBJECT

  private slots:
    void dictionary();
    void petRadionuclideCodes();
    void petUnits();
    void tags_data();
    void tags();
    void keyLookup();
    void values_data();
    void values();

    void headerAttributes();
    void headerAttributesErrors();
    void headerAttributesCopies();

    void ecatAttributes_data();
    void ecatAttributes();
    void ecatWrite();
    void ecatBirthDate();
    void ecatRadionuclide_data();
    void ecatRadionuclide();
    void ecatRadionuclideCode();
    void ecatCalibrationUnits_data();
    void ecatCalibrationUnits();
    void ecatReconstructionMethod_data();
    void ecatReconstructionMethod();
    void ecatReconstructionType();
    void ecatNativeFieldsKept();
    void ecatAcquisitionType();
    void ecatNoPlaceholders();
    void ecatReconstructionDiameter_data();
    void ecatReconstructionDiameter();
    void ecatReconstructionDiameterWritten();
    void ecatAcquisitionTypeOfFile_data();
    void ecatAcquisitionTypeOfFile();
    void ecatSeriesType_data();
    void ecatSeriesType();

    void philipsAttributes_data();
    void philipsAttributes();
    void philipsWrite();

    void concordeAttributes();

    void niftiEarlierAttributes();
    void niftiWrite_data();
    void niftiWrite();
    void niftiBids();

    void conversionPhilipsNifti();
    void conversionConcordeEcat();
    void conversionConcordeSubject();
    void updateSections();
    void conversionEcatFrames();

  private:
    QTemporaryDir m_tmp;
};

//---------------------------------------------------------------------------------------------
// every key of libmedio has the tag, VR and VM of the DICOM data dictionary

void TestMedIOAttributes::dictionary()
{
  QFile file(QString(ATTRIBUTES_TEST_DATA_DIR) + "/dicom_dictionary.json");
  QVERIFY(file.open(QIODevice::ReadOnly));
  const QJsonObject json = QJsonDocument::fromJson(file.readAll()).object();
  const QJsonObject expected = json["keys"].toObject();
  const QJsonObject sequences = json["sequences"].toObject();
  QVERIFY(expected.isEmpty() == false);

  const QList<const CMedIOHeaderDictionary::Entry*> keys = CMedIOHeaderDictionary::entries();
  QCOMPARE(keys.size(), expected.size());

  QSet<quint32> sequenceTags;
  foreach(const QJsonValue& s, sequences) {
    quint32 tag = 0;
    QVERIFY(CMedIOHeaderDictionary::parseTag(s.toObject()["tag"].toString(), tag));
    QCOMPARE(s.toObject()["vr"].toString(), QString("SQ"));
    sequenceTags.insert(tag);
  }

  foreach(const CMedIOHeaderDictionary::Entry* key, keys) {
    const QString keyword = QString::fromLatin1(key->keyword);
    QVERIFY2(expected.contains(keyword), qPrintable(keyword));
    const QJsonObject e = expected[keyword].toObject();
    QCOMPARE(CMedIOHeaderDictionary::tagString(key->tag), e["tag"].toString());
    QCOMPARE(QString::fromLatin1(key->vr), e["vr"].toString());
    QCOMPARE(QString::fromLatin1(key->vm), e["vm"].toString());
    QVERIFY(key->sequence == 0 || sequenceTags.contains(key->sequence));

    // JSON value of the VR
    const QString vr = QString::fromLatin1(key->vr);
    if(vr == "DS" || vr == "IS")
      QCOMPARE(key->type, CMedIOHeaderDictionary::Number);
    else if(vr == "DA")
      QCOMPARE(key->type, CMedIOHeaderDictionary::Date);
    else if(vr == "DT")
      QCOMPARE(key->type, CMedIOHeaderDictionary::DateTime);
    else if(vr == "SQ")
      QCOMPARE(key->type, CMedIOHeaderDictionary::Code);
    else if(QString::fromLatin1(key->vm) != "1")
      QCOMPARE(key->type, CMedIOHeaderDictionary::Strings);
    else
      QCOMPARE(key->type, CMedIOHeaderDictionary::String);
  }
}

//---------------------------------------------------------------------------------------------
// tags as number and as string

// The codes of the PET radionuclides, which DICOM series are written with: those of DICOM
// PS3.16 CID 4020 "PET Radionuclide" as pydicom has them (data/dicom_dictionary.json).
void TestMedIOAttributes::petRadionuclideCodes()
{
  QFile file(QString(ATTRIBUTES_TEST_DATA_DIR) + "/dicom_dictionary.json");
  QVERIFY(file.open(QIODevice::ReadOnly));
  const QJsonObject expected = QJsonDocument::fromJson(file.readAll()).object()["pet_radionuclides"].toObject();
  QVERIFY(expected.size() >= 30);

  for(QJsonObject::const_iterator it = expected.constBegin(); it != expected.constEnd(); ++it) {
    // by the code meaning ("^18^Fluorine") and by the name of the isotope ("F-18")
    QJsonObject code = it.value().toObject();
    code["CodeMeaning"] = it.key();
    QVERIFY2(MedIOHeaderMapping::petRadionuclideCode(it.key()).toObject() == code, qPrintable(it.key()));
    const QString isotope = MedIOHeaderMapping::isotopeOfRadionuclideCode(code);
    QVERIFY2(isotope.isEmpty() == false, qPrintable(it.key()));
    QVERIFY2(MedIOHeaderMapping::petRadionuclideCode(isotope).toObject() == code, qPrintable(isotope));
  }
  QCOMPARE(MedIOHeaderMapping::petRadionuclideCode("F-18").toObject(),
           (QJsonObject{{"CodeValue", "77004003"}, {"CodingSchemeDesignator", "SCT"}, {"CodeMeaning", "^18^Fluorine"}}));
  QCOMPARE(MedIOHeaderMapping::petRadionuclideCode("18F"), MedIOHeaderMapping::petRadionuclideCode("Fluorine-18"));

  // radionuclides the context group does not have get no code
  foreach(const QString& name, QStringList() << "La-133" << "Tc-99m" << "Lu-177" << "I-131" << "I-123" << "F-19" << "Tc-94"
                                             << "Mn-51m" << "N/A" << "")
    QVERIFY2(MedIOHeaderMapping::petRadionuclideCode(name).isUndefined(), qPrintable(name));
}

// The terms for the units of the values of PET images: the Defined Terms of Units
// (0054,1001) in DICOM PS3.3 C.8.9.1.1.3, written down from the standard. They are
// recognized whatever their case; other ways to write a unit are no terms.
void TestMedIOAttributes::petUnits()
{
  const QStringList terms = QStringList() << "CNTS" << "NONE" << "CM2" << "CM2ML" << "PCNT" << "CPS" << "BQML" << "MGMINML"
                                          << "UMOLMINML" << "MLMING" << "MLG" << "1CM" << "UMOLML" << "PROPCNTS" << "PROPCPS"
                                          << "MLMINML" << "MLML" << "GML" << "STDDEV";
  QCOMPARE(terms.size(), 19);
  foreach(const QString& term, terms) {
    QCOMPARE(MedIOHeaderMapping::petUnits(term), term);
    QCOMPARE(MedIOHeaderMapping::petUnits(term.toLower()), term);
    QCOMPARE(MedIOHeaderMapping::petUnits(" " + term.left(1) + term.mid(1).toLower() + "\t"), term);
  }

  foreach(const QString& text, QStringList() << "" << " " << "Bq/ml" << "kBq/cc" << "KBQCC" << "1/cm" << "counts" << "PROP CPS"
                                             << "PROPCPS/s" << "SUV" << "g/ml" << "BQML2" << "arbitrary units")
    QVERIFY2(MedIOHeaderMapping::petUnits(text).isEmpty(), qPrintable(text));
}

void TestMedIOAttributes::tags_data()
{
  QTest::addColumn<QString>("text");
  QTest::addColumn<bool>("valid");
  QTest::addColumn<uint>("tag");

  QTest::newRow("tuple")            << "(0010,1030)" << true  << 0x00101030u;
  QTest::newRow("without brackets") << "0010,1030"   << true  << 0x00101030u;
  QTest::newRow("hex digits")       << "00101030"    << true  << 0x00101030u;
  QTest::newRow("lower case")       << "(0029,10ab)" << true  << 0x002910ABu;
  QTest::newRow("spaces")           << " (0008,103E) " << true << 0x0008103Eu;
  QTest::newRow("one bracket")      << "(0010,1030"  << false << 0u;
  QTest::newRow("too short")        << "(010,1030)"  << false << 0u;
  QTest::newRow("no hex")           << "(00G0,1030)" << false << 0u;
  QTest::newRow("keyword")          << "PatientWeight" << false << 0u;
  QTest::newRow("empty")            << ""            << false << 0u;
}

void TestMedIOAttributes::tags()
{
  QFETCH(QString, text);
  QFETCH(bool, valid);
  QFETCH(uint, tag);

  quint32 parsed = 0;
  QCOMPARE(CMedIOHeaderDictionary::parseTag(text, parsed), valid);
  if(valid) {
    QCOMPARE(parsed, static_cast<quint32>(tag));
    QCOMPARE(CMedIOHeaderDictionary::parseTag(CMedIOHeaderDictionary::tagString(parsed), parsed), true);
    QCOMPARE(parsed, static_cast<quint32>(tag));
  }
}

//---------------------------------------------------------------------------------------------

void TestMedIOAttributes::keyLookup()
{
  QCOMPARE(CMedIOHeaderDictionary::tagString(0x00101030), QString("(0010,1030)"));
  QCOMPARE(CMedIOHeaderDictionary::tagString(0x0008103E), QString("(0008,103E)"));

  // by keyword, tag and tag string
  const CMedIOHeaderDictionary::Entry* weight = CMedIOHeaderDictionary::entry("PatientWeight");
  QVERIFY(weight != NULL);
  QCOMPARE(weight->tag, 0x00101030u);
  QCOMPARE(QString(weight->unit), QString("kg"));
  QVERIFY(CMedIOHeaderDictionary::entry(0x00101030) == weight);
  QVERIFY(CMedIOHeaderDictionary::entry("(0010,1030)") == weight);
  QVERIFY(CMedIOHeaderDictionary::entry("00101030") == weight);
  QCOMPARE(CMedIOHeaderDictionary::tag("PatientWeight"), 0x00101030u);
  QCOMPARE(CMedIOHeaderDictionary::tag("(0010,1030)"), 0x00101030u);

  // attribute of a sequence
  const CMedIOHeaderDictionary::Entry* dose = CMedIOHeaderDictionary::entry("(0018,1074)");
  QVERIFY(dose != NULL);
  QCOMPARE(QString(dose->keyword), QString("RadionuclideTotalDose"));
  QCOMPARE(CMedIOHeaderDictionary::tagString(dose->sequence), QString("(0054,0016)"));
  QCOMPARE(QString(dose->unit), QString("Bq"));

  // frame keys
  QCOMPARE(CMedIOHeaderDictionary::entry("DecayFactor")->scope, CMedIOHeaderDictionary::FrameHeader);
  QCOMPARE(CMedIOHeaderDictionary::entry("PatientName")->scope, CMedIOHeaderDictionary::MainHeader);

  // unknown keys and tags
  QVERIFY(CMedIOHeaderDictionary::entry("PatientWeigth") == NULL);
  QVERIFY(CMedIOHeaderDictionary::entry(0x00291010) == NULL);
  QCOMPARE(CMedIOHeaderDictionary::tag("(0029,1010)"), 0x00291010u);
  QCOMPARE(CMedIOHeaderDictionary::tag("Unknown"), 0u);

  // normalized keys: keyword of known tags, tag string of unknown tags
  QCOMPARE(CMedIOHeaderDictionary::normalizedKey("(0010,1030)"), QString("PatientWeight"));
  QCOMPARE(CMedIOHeaderDictionary::normalizedKey("00101030"), QString("PatientWeight"));
  QCOMPARE(CMedIOHeaderDictionary::normalizedKey("PatientWeight"), QString("PatientWeight"));
  QCOMPARE(CMedIOHeaderDictionary::normalizedKey("00291010"), QString("(0029,1010)"));
  QCOMPARE(CMedIOHeaderDictionary::normalizedKey("ECAT7"), QString("ECAT7"));
}

//---------------------------------------------------------------------------------------------
// JSON values of the keys

void TestMedIOAttributes::values_data()
{
  QTest::addColumn<QString>("key");
  QTest::addColumn<QString>("json");   // {"v": value}
  QTest::addColumn<bool>("valid");

  QTest::newRow("string")             << "PatientName" << "\"Doe^John\"" << true;
  QTest::newRow("string as number")   << "PatientName" << "1" << false;
  QTest::newRow("number")             << "PatientWeight" << "8.63" << true;
  QTest::newRow("number as string")   << "PatientWeight" << "\"8.63\"" << false;
  QTest::newRow("date")               << "PatientBirthDate" << "\"1926-06-03\"" << true;
  QTest::newRow("date DICOM")         << "PatientBirthDate" << "\"19260603\"" << false;
  QTest::newRow("date invalid")       << "PatientBirthDate" << "\"1926-13-03\"" << false;
  QTest::newRow("date time UTC")      << "AcquisitionDateTime" << "\"2026-06-03T17:04:56Z\"" << true;
  QTest::newRow("date time offset")   << "AcquisitionDateTime" << "\"2026-06-03T19:04:56+02:00\"" << true;
  QTest::newRow("date time fraction") << "AcquisitionDateTime" << "\"2026-06-03T19:04:56.837\"" << true;
  QTest::newRow("date time no zone")  << "AcquisitionDateTime" << "\"2026-06-03T19:04:56\"" << true;
  QTest::newRow("date time DICOM")    << "AcquisitionDateTime" << "\"20260603190456\"" << false;
  QTest::newRow("date only")          << "AcquisitionDateTime" << "\"2026-06-03\"" << false;
  QTest::newRow("strings")            << "CorrectedImage" << "[\"ATTN\", \"DECY\"]" << true;
  QTest::newRow("strings single")     << "CorrectedImage" << "\"ATTN\"" << false;
  QTest::newRow("strings mixed")      << "CorrectedImage" << "[\"ATTN\", 1]" << false;
  QTest::newRow("code")               << "RadionuclideCodeSequence"
                                      << "{\"CodeValue\": \"C-111A1\", \"CodingSchemeDesignator\": \"SRT\", \"CodeMeaning\": \"^18^Fluorine\"}" << true;
  QTest::newRow("code unknown field") << "RadionuclideCodeSequence" << "{\"Value\": \"C-111A1\"}" << false;
  QTest::newRow("code number")        << "RadionuclideCodeSequence" << "{\"CodeValue\": 1}" << false;
}

void TestMedIOAttributes::values()
{
  QFETCH(QString, key);
  QFETCH(QString, json);
  QFETCH(bool, valid);

  const QJsonObject object = QJsonDocument::fromJson(QString("{\"v\": %1}").arg(json).toUtf8()).object();
  QVERIFY(object.contains("v"));
  QCOMPARE(CMedIOHeaderDictionary::isValid(*CMedIOHeaderDictionary::entry(key), object["v"]), valid);
}

//---------------------------------------------------------------------------------------------
// attributes kept in the header object (a header type without attributes of its
// own format: everything is kept in the object)

void TestMedIOAttributes::headerAttributes()
{
  CECAT7SubHeaderNorm header;
  QVERIFY(header.attributes().isEmpty());

  // by keyword, tag string and tag number
  QVERIFY(header.setAttribute("PatientWeight", 8.63));
  QVERIFY(header.setAttribute("(0010,0010)", QString("Doe^John")));
  QVERIFY(header.setAttribute(0x00181074, 60780000.0));   // (0018,1074) RadionuclideTotalDose

  QCOMPARE(header.attribute("PatientWeight").toDouble(), 8.63);
  QCOMPARE(header.attribute("(0010,1030)").toDouble(), 8.63);
  QCOMPARE(header.attribute(0x00101030).toDouble(), 8.63);
  QCOMPARE(header.attribute("PatientName").toString(), QString("Doe^John"));
  QCOMPARE(header.attribute("RadionuclideTotalDose").toDouble(), 60780000.0);
  QVERIFY(header.attribute("PatientID").isUndefined());

  // stored under the keyword
  QJsonObject json = header.attributes();
  QCOMPARE(json.size(), 3);
  QVERIFY(json.contains("PatientName") && json.contains("PatientWeight") && json.contains("RadionuclideTotalDose"));

  // unknown keys and tags of private attributes (stored as tag string)
  QVERIFY(header.setAttribute("00291010", QString("private")));
  QVERIFY(header.setAttribute("MyKey", QJsonObject{{"a", 1}}));
  QCOMPARE(header.attribute("(0029,1010)").toString(), QString("private"));
  QCOMPARE(header.attribute(0x00291010).toString(), QString("private"));
  QVERIFY(header.attributes().contains("(0029,1010)"));
  QCOMPARE(header.attribute("MyKey").toObject()["a"].toInt(), 1);

  // the whole object changed and given back; null removes a key
  json = header.attributes();
  json["PatientWeight"] = 9.5;
  json["PatientName"] = QJsonValue(QJsonValue::Null);
  QVERIFY(header.updateAttributes(json));
  QCOMPARE(header.attribute("PatientWeight").toDouble(), 9.5);
  QVERIFY(header.attribute("PatientName").isUndefined());
  QCOMPARE(header.attribute("RadionuclideTotalDose").toDouble(), 60780000.0);

  // frame attributes of all frames
  QJsonArray frames;
  frames.append(QJsonObject{{"DecayFactor", 1.00158}});
  QVERIFY(header.setAttribute(CMedIOHeaderDictionary::FramesKey, frames));
  QCOMPARE(header.attribute("Frames").toArray().size(), 1);
}

void TestMedIOAttributes::headerAttributesErrors()
{
  CECAT7SubHeaderNorm header;
  QVERIFY(header.setAttribute("PatientWeight", 8.63));
  const QJsonObject before = header.attributes();

  // invalid values: nothing is changed, also not the valid keys of the same call
  QJsonObject changes;
  changes["PatientName"] = QString("Doe^John");
  changes["PatientWeight"] = QString("heavy");
  QVERIFY(header.updateAttributes(changes) == false);
  QCOMPARE(header.attributes(), before);

  QVERIFY(header.setAttribute("PatientBirthDate", QString("19260603")) == false);
  QVERIFY(header.setAttribute("AcquisitionDateTime", QString("2026-06-03")) == false);
  QVERIFY(header.setAttribute("CorrectedImage", QString("ATTN")) == false);
  QVERIFY(header.setAttribute("Frames", QJsonArray{1, 2}) == false);
  QCOMPARE(header.attributes(), before);

  // a key given as keyword and as tag
  changes = QJsonObject();
  changes["PatientWeight"] = 1.0;
  changes["(0010,1030)"] = 2.0;
  QVERIFY(header.updateAttributes(changes) == false);
  QCOMPARE(header.attributes(), before);
}

void TestMedIOAttributes::headerAttributesCopies()
{
  CECAT7SubHeaderNorm header;
  QVERIFY(header.setAttribute("PatientWeight", 8.63));

  CECAT7SubHeaderNorm copy(header);
  QCOMPARE(copy.attributes(), header.attributes());

  QScopedPointer<CMedIOHeader> clone(header.clone());
  QCOMPARE(clone->attributes(), header.attributes());

  CECAT7SubHeaderNorm assigned;
  assigned = header;
  QCOMPARE(assigned.attributes(), header.attributes());

  // the copies are independent
  QVERIFY(copy.setAttribute("PatientWeight", 1.0));
  QCOMPARE(header.attribute("PatientWeight").toDouble(), 8.63);
}

//---------------------------------------------------------------------------------------------
// ECAT7: attributes of the test datasets, compared with the values of the
// nibabel header (<file>.json) and with the DICOM series the files were
// exported from (dicom/<name>.json, pydicom)

void TestMedIOAttributes::ecatAttributes_data()
{
  QTest::addColumn<QString>("file");
  QTest::addColumn<QString>("dicom");

  QTest::newRow("pet-static")  << "ecat/pet-static.v" << "dicom/pet-static";
  QTest::newRow("pet-dynamic") << "ecat/pet-dynamic.v" << "dicom/pet-dynamic";
}

void TestMedIOAttributes::ecatAttributes()
{
  QFETCH(QString, file);
  QFETCH(QString, dicom);

  const QJsonObject expected = expectedValues(file)["attributes"].toObject();
  const QJsonObject original = expectedValues(dicom)["attributes"].toObject();
  QVERIFY(expected.isEmpty() == false && original.isEmpty() == false);

  CECATFile ecat(medioTestDataDir() + "/" + file);
  QVERIFY(ecat.open(QIODevice::ReadOnly));
  CECATMainHeader* mh = NULL;
  QVERIFY(ecat.readMainHeader(mh));
  QScopedPointer<CECATMainHeader> mhGuard(mh);

  const QJsonObject main = mh->attributes();
  COMPARE_ATTRIBUTES(main, expected["main"].toObject());

  // the values that ECAT7 stores like DICOM, as far as the file has them (the
  // times are UTC in ECAT7 and local time without time zone in the DICOM
  // series, PatientSex O is no ECAT7 value)
  QStringList same;
  foreach(const QString& key, QStringList() << "PatientName" << "PatientID" << "PatientBirthDate" << "PatientSize"
                                            << "PatientWeight" << "Radiopharmaceutical" << "RadionuclideTotalDose"
                                            << "RadionuclideHalfLife" << "EnergyWindowLowerLimit"
                                            << "EnergyWindowUpperLimit" << "Units") {
    if(main.contains(key))
      same.append(key);
  }
  QVERIFY(same.size() >= 9);
  COMPARE_ATTRIBUTES(main, original["main"].toObject(), same);

  // native fields of the main header, without the fields describing the image data
  const QJsonObject native = main["ECAT7"].toObject();
  QCOMPARE(native["Patient_Weight"].toDouble(), main["PatientWeight"].toDouble());
  QCOMPARE(native["Patient_Height"].toDouble(), 100.0);
  QCOMPARE(native["Data_Units"].toString(), expectedValues(file)["main_header"].toObject()["data_units"].toString());
  QCOMPARE(native["Patient_Sex"].toString(), QString("U"));
  foreach(const QString& field, QStringList() << "Magic_Number" << "File_Type" << "Num_Planes" << "Num_Frames"
                                              << "Calibration_Factor" << "Plane_Separation" << "Init_Bed_Position")
    QVERIFY2(native.contains(field) == false, qPrintable(field));

  // frames
  const QJsonArray expectedFrames = expected["frames"].toArray();
  const QJsonArray originalFrames = original["frames"].toArray();
  const QList<short> frames = ecat.frameNumbers();
  QCOMPARE(frames.size(), expectedFrames.size());
  QCOMPARE(frames.size(), originalFrames.size());
  for(int i=0; i < frames.size(); i++) {
    CECATSubHeader* sh = NULL;
    QVERIFY(ecat.readSubHeader(sh, frames[i]));
    QScopedPointer<CECATSubHeader> shGuard(sh);
    const QJsonObject frame = sh->attributes();
    COMPARE_ATTRIBUTES(frame, expectedFrames[i].toObject());
    COMPARE_ATTRIBUTES(frame, originalFrames[i].toObject(), QStringList() << "ActualFrameDuration" << "DecayFactor");
    QVERIFY(frame["ECAT7"].toObject().contains("Annotation"));
    QVERIFY(frame["ECAT7"].toObject().contains("Scale_Factor") == false);
  }
}

//---------------------------------------------------------------------------------------------
// ECAT7: attributes written into a file

void TestMedIOAttributes::ecatWrite()
{
  const QString path = m_tmp.filePath("attributes.v");

  CECAT7MainHeader header(NULL, CECATMainHeader::ECAT7_Volume16);
  QJsonObject changes;
  changes["PatientName"] = QString("Doe^Jane");
  changes["(0010,0020)"] = QString("P-123");                  // PatientID as tag string
  changes["PatientBirthDate"] = QString("1980-02-29");
  changes["PatientSex"] = QString("O");                       // no ECAT7 value
  changes["PatientAge"] = QString("046Y");
  changes["PatientSize"] = 1.82;
  changes["PatientWeight"] = 71.5;
  changes["PatientPosition"] = QString("HFS");
  changes["AcquisitionDateTime"] = QString("2026-06-03T19:04:56+02:00");
  changes["RadiopharmaceuticalStartDateTime"] = QString("2026-06-03T15:40:00Z");
  changes["RadionuclideTotalDose"] = 250.5e6;
  changes["RadionuclideHalfLife"] = 6586.2;
  changes["EnergyWindowLowerLimit"] = 435.0;
  changes["Units"] = QString("BQML");
  changes["SeriesInstanceUID"] = QString("1.2.3.4");          // no ECAT7 field
  changes["Philips"] = QJsonObject{{"weight", 71500}};         // other format
  QVERIFY(header.updateAttributes(changes));

  // the native fields in the units of ECAT7
  QCOMPARE(QString(header.patient_ID()), QString("P-123"));
  QCOMPARE(header.patient_Height(), 182.0f);
  QCOMPARE(header.patient_Weight(), 71.5f);
  QCOMPARE(static_cast<qint64>(header.scan_Start_Time()), Q_INT64_C(1780506296));   // 17:04:56 UTC
  QCOMPARE(header.patient_Sex(), CECAT7MainHeader::Sex_Unknown);
  QCOMPARE(header.patient_Orientation(), CECAT7MainHeader::HF_Supine);
  QCOMPARE(QString(header.data_Units()), QString("Bq/ml"));
  QCOMPARE(header.dosage(), 250.5e6f);

  // values ECAT7 cannot store are kept in the object
  QJsonObject json = header.attributes();
  QCOMPARE(json["PatientSex"].toString(), QString("O"));
  QCOMPARE(json["SeriesInstanceUID"].toString(), QString("1.2.3.4"));
  QCOMPARE(json["Philips"].toObject()["weight"].toInt(), 71500);
  QCOMPARE(json["AcquisitionDateTime"].toString(), QString("2026-06-03T17:04:56Z"));
  QCOMPARE(json["PatientSize"].toDouble(), 1.82);

  // native fields: changed through the section of the format
  QVERIFY(header.updateAttributes(QJsonObject{{"ECAT7", QJsonObject{{"Patient_Weight", 70.0}, {"Isotope_Name", "F-18"}}}}));
  QCOMPARE(header.attribute("PatientWeight").toDouble(), 70.0);
  QCOMPARE(QString(header.isotope_Name()), QString("F-18"));
  QVERIFY(header.updateAttributes(QJsonObject{{"ECAT7", QJsonObject{{"Num_Planes", 2}}}}) == false);
  QVERIFY(header.updateAttributes(QJsonObject{{"ECAT7", QJsonObject{{"Lwr_True_Thres", 70000}}}}) == false);
  QVERIFY(header.updateAttributes(QJsonObject{{"PatientPosition", "XYZ"}}));   // kept in the object
  QCOMPARE(header.patient_Orientation(), CECAT7MainHeader::Orient_Unknown);
  QVERIFY(header.updateAttributes(QJsonObject{{"PatientPosition", "HFS"}}));

  // the whole object changed and given back: the changed attribute wins
  json = header.attributes();
  json["PatientWeight"] = 72.0;
  QVERIFY(header.updateAttributes(json));
  QCOMPARE(header.patient_Weight(), 72.0f);

  // write and read back: the keys ECAT7 stores
  json = header.attributes();
  {
    CECATFile file(path, CECATMainHeader::ECAT7_Volume16);
    QVERIFY(file.open(QIODevice::WriteOnly));
    header.setMedIOData(&file);
    QVERIFY(file.writeMainHeader(header));
    header.setMedIOData(NULL);

    // a frame, so that the file can be read
    CMedIOVolume volume;
    QVERIFY(volume.setData(2, 2, 2, CMedIOVolume::Int16, QByteArray(16, 0)));
    QVERIFY(file.writeVolume(volume, 1));
    file.close();
  }
  CECATFile file(path);
  QVERIFY(file.open(QIODevice::ReadOnly));
  CECATMainHeader* mh = NULL;
  QVERIFY(file.readMainHeader(mh));
  QScopedPointer<CECATMainHeader> mhGuard(mh);
  const QJsonObject written = mh->attributes();
  COMPARE_ATTRIBUTES(written, json, QStringList() << "PatientName" << "PatientID" << "PatientBirthDate" << "PatientAge"
                                                << "PatientSize" << "PatientWeight" << "PatientPosition"
                                                << "AcquisitionDateTime" << "RadiopharmaceuticalStartDateTime"
                                                << "RadionuclideTotalDose" << "RadionuclideHalfLife"
                                                << "EnergyWindowLowerLimit" << "Units");
  QVERIFY(written.contains("PatientSex") == false);
  QVERIFY(written.contains("SeriesInstanceUID") == false);
  QVERIFY(written.contains("Philips") == false);
}

//---------------------------------------------------------------------------------------------
// ECAT7 birth dates: Unix time of midnight in the time zone of the writer;
// the date is the same on every machine

void TestMedIOAttributes::ecatBirthDate()
{
  CECAT7MainHeader header;
  const qint64 midnightUTC = static_cast<qint64>(QDate(1970, 1, 1).daysTo(QDate(1926, 6, 3))) * 86400;

  // written at midnight UTC, Europe/Berlin (+01:00), Asia/Tokyo (+09:00), Pacific/Honolulu (-10:00)
  foreach(int offsetHours, QList<int>() << 0 << 1 << 9 << -10) {
    header.setPatient_Birth_Date(static_cast<time_t>(midnightUTC - offsetHours * 3600));
    QCOMPARE(header.attribute("PatientBirthDate").toString(), QString("1926-06-03"));
  }

  // written by libmedio: midnight of the local time, as the times of ECAT7 files are
  // the local time of the scanner (CTI/Siemens, ROVER). Expected values: the offsets
  // of the zones from UTC on 1980-06-15 (Europe/Berlin and America/Los_Angeles have
  // daylight saving time) and their standard time on 1926-06-03 (before 1970 the
  // daylight saving time is not known on every system). The date read is the same
  // in every time zone.
  const qint64 summer1980 = static_cast<qint64>(QDate(1970, 1, 1).daysTo(QDate(1980, 6, 15))) * 86400;
  const struct { const char* zone; int offset1980; int offset1926; } zones[] = {
    { "UTC", 0, 0 }, { "Europe/Berlin", 2, 1 }, { "Asia/Tokyo", 9, 9 }, { "America/Los_Angeles", -7, -8 },
  };
  for(unsigned i = 0; i < sizeof(zones) / sizeof(zones[0]); i++) {
    CECAT7MainHeader written;
    {
      MedIOTestTimeZone zone(zones[i].zone);
      QVERIFY(written.setAttribute("PatientBirthDate", QString("1980-06-15")));
      QCOMPARE(static_cast<qint64>(written.patient_Birth_Date()), summer1980 - zones[i].offset1980 * 3600);
      QCOMPARE(written.patient_Birth_Date_Qt(), QDate(1980, 6, 15));
      QCOMPARE(written.attribute("PatientBirthDate").toString(), QString("1980-06-15"));
    }
    foreach(const char* reader, QList<const char*>() << "UTC" << "Europe/Berlin" << "Asia/Tokyo" << "America/Los_Angeles") {
      MedIOTestTimeZone zone(reader);
      QCOMPARE(written.attribute("PatientBirthDate").toString(), QString("1980-06-15"));
    }

    MedIOTestTimeZone zone(zones[i].zone);
    QVERIFY(written.setAttribute("PatientBirthDate", QString("1926-06-03")));
    QCOMPARE(static_cast<qint64>(written.patient_Birth_Date()), midnightUTC - zones[i].offset1926 * 3600);
    QCOMPARE(written.attribute("PatientBirthDate").toString(), QString("1926-06-03"));
  }

  // an unchanged date is not written again
  QVERIFY(header.setAttribute("PatientBirthDate", QString("1926-06-03")));
  QCOMPARE(static_cast<qint64>(header.patient_Birth_Date()), midnightUTC + 10 * 3600);

  QVERIFY(header.setAttribute("PatientBirthDate", QJsonValue(QJsonValue::Null)));
  QVERIFY(header.attribute("PatientBirthDate").isUndefined());
}

//---------------------------------------------------------------------------------------------
// ECAT7 isotope name ("F-18") and the code meaning of the DICOM radionuclide code
// ("^18^Fluorine"): the name gives the attribute and the attribute sets the name.
// Expected values: the code meanings of the radionuclides of DICOM PS3.16 (context
// groups 18 and 4020) and the isotope names as CTI/Siemens and ROVER write them.

void TestMedIOAttributes::ecatRadionuclide_data()
{
  QTest::addColumn<QString>("isotope");
  QTest::addColumn<QString>("meaning");

  QTest::newRow("C-11")   << "C-11"   << "^11^Carbon";
  QTest::newRow("N-13")   << "N-13"   << "^13^Nitrogen";
  QTest::newRow("O-15")   << "O-15"   << "^15^Oxygen";
  QTest::newRow("F-18")   << "F-18"   << "^18^Fluorine";
  QTest::newRow("Cu-64")  << "Cu-64"  << "^64^Copper";
  QTest::newRow("Ga-68")  << "Ga-68"  << "^68^Gallium";
  QTest::newRow("Ge-68")  << "Ge-68"  << "^68^Germanium";
  QTest::newRow("Rb-82")  << "Rb-82"  << "^82^Rubidium";
  QTest::newRow("Zr-89")  << "Zr-89"  << "^89^Zirconium";
  QTest::newRow("Tc-99m") << "Tc-99m" << "^99m^Technetium";
  QTest::newRow("I-124")  << "I-124"  << "^124^Iodine";
  QTest::newRow("La-133") << "La-133" << "^133^Lanthanum";
}

void TestMedIOAttributes::ecatRadionuclide()
{
  QFETCH(QString, isotope);
  QFETCH(QString, meaning);
  const QJsonObject code{{"CodeMeaning", meaning}};

  // the isotope name gives the attribute
  CECAT7MainHeader named(NULL, CECATMainHeader::ECAT7_Volume16);
  named.setIsotope_Name(isotope.toLatin1().constData());
  QCOMPARE(named.attribute("RadionuclideCodeSequence").toObject(), code);

  // the attribute sets the isotope name, also in a file
  CECAT7MainHeader header(NULL, CECATMainHeader::ECAT7_Volume16);
  QVERIFY(header.setAttribute("RadionuclideCodeSequence", code));
  QCOMPARE(QString(header.isotope_Name()), isotope);
  QCOMPARE(header.attribute("RadionuclideCodeSequence").toObject(), code);

  const QString path = m_tmp.filePath("radionuclide-" + isotope + ".v");
  {
    CECATFile file(path, CECATMainHeader::ECAT7_Volume16);
    QVERIFY(file.open(QIODevice::WriteOnly));
    header.setMedIOData(&file);
    QVERIFY(file.writeMainHeader(header));
    header.setMedIOData(NULL);
    CMedIOVolume volume;
    QVERIFY(volume.setData(2, 2, 2, CMedIOVolume::Int16, QByteArray(16, 0)));
    QVERIFY(file.writeVolume(volume, 1));
    file.close();
  }
  CECATFile file(path);
  QVERIFY(file.open(QIODevice::ReadOnly));
  CECATMainHeader* mh = NULL;
  QVERIFY(file.readMainHeader(mh));
  QScopedPointer<CECATMainHeader> mhGuard(mh);
  QCOMPARE(QString(static_cast<CECAT7MainHeader*>(mh)->isotope_Name()), isotope);
  QCOMPARE(mh->attribute("RadionuclideCodeSequence").toObject(), code);
}

void TestMedIOAttributes::ecatRadionuclideCode()
{
  const QJsonObject fluorine{{"CodeMeaning", "^18^Fluorine"}};

  // other spellings of the isotope are read, and kept if the same radionuclide is set
  foreach(const QString& name, QStringList() << "18F" << "F18" << "f-18" << "F 18") {
    CECAT7MainHeader header;
    header.setIsotope_Name(name.toLatin1().constData());
    QCOMPARE(header.attribute("RadionuclideCodeSequence").toObject(), fluorine);
    QVERIFY(header.updateAttributes(header.attributes()));
    QVERIFY(header.setAttribute("RadionuclideCodeSequence", fluorine));
    QCOMPARE(QString(header.isotope_Name()), name);
  }

  // text that is no isotope gives no attribute
  foreach(const QString& name, QStringList() << "" << "N/A" << "FDG" << "Xx-12" << "18") {
    CECAT7MainHeader header;
    header.setIsotope_Name(name.toLatin1().constData());
    QVERIFY2(header.attribute("RadionuclideCodeSequence").isUndefined(), qPrintable(name));
  }

  // a complete code: ECAT7 stores the radionuclide, the header object keeps the code
  const QJsonObject complete{{"CodeValue", "C-111A1"}, {"CodingSchemeDesignator", "SRT"}, {"CodeMeaning", "^18^Fluorine"}};
  CECAT7MainHeader header;
  QVERIFY(header.setAttribute("RadionuclideCodeSequence", complete));
  QCOMPARE(QString(header.isotope_Name()), QString("F-18"));
  QCOMPARE(header.attribute("RadionuclideCodeSequence").toObject(), complete);
  QScopedPointer<CMedIOHeader> copy(header.clone());
  QCOMPARE(copy->attribute("RadionuclideCodeSequence").toObject(), complete);

  // the isotope name of the header wins over a code of another radionuclide
  header.setIsotope_Name("C-11");
  QCOMPARE(header.attribute("RadionuclideCodeSequence").toObject(), (QJsonObject{{"CodeMeaning", "^11^Carbon"}}));

  // a code without a known radionuclide is kept in the object, the isotope name is cleared
  const QJsonObject unknown{{"CodeMeaning", "^1^Unobtainium"}};
  QVERIFY(header.setAttribute("RadionuclideCodeSequence", unknown));
  QCOMPARE(QString(header.isotope_Name()), QString(""));
  QCOMPARE(header.attribute("RadionuclideCodeSequence").toObject(), unknown);

  // removed: no isotope name; text that is no isotope stays
  QVERIFY(header.setAttribute("RadionuclideCodeSequence", fluorine));
  QCOMPARE(QString(header.isotope_Name()), QString("F-18"));
  QVERIFY(header.setAttribute("RadionuclideCodeSequence", QJsonValue(QJsonValue::Null)));
  QCOMPARE(QString(header.isotope_Name()), QString(""));
  QVERIFY(header.attribute("RadionuclideCodeSequence").isUndefined());
  header.setIsotope_Name("FDG");
  QVERIFY(header.setAttribute("RadionuclideCodeSequence", unknown));
  QCOMPARE(QString(header.isotope_Name()), QString("FDG"));
  QVERIFY(header.setAttribute("RadionuclideCodeSequence", QJsonValue(QJsonValue::Null)));
  QCOMPARE(QString(header.isotope_Name()), QString("FDG"));
}

//---------------------------------------------------------------------------------------------
// ECAT7 Calibration_Units (0 uncalibrated, 1 calibrated, 2 processed) follows the
// attribute Units: an activity concentration is calibrated, counts, other units or no
// units are not.

void TestMedIOAttributes::ecatCalibrationUnits_data()
{
  QTest::addColumn<QString>("units");   // empty: removed
  QTest::addColumn<int>("before");
  QTest::addColumn<int>("after");

  QTest::newRow("BQML")              << "BQML"    << 0 << 1;
  QTest::newRow("Bq/ml")             << "Bq/ml"   << 0 << 1;
  QTest::newRow("Bq/cc")             << "Bq/cc"   << 0 << 1;
  QTest::newRow("kBq/ml")            << "kBq/ml"  << 0 << 1;
  QTest::newRow("KBQCC")             << "KBQCC"   << 0 << 1;
  QTest::newRow("MBq/ml")            << "MBq/ml"  << 0 << 1;
  QTest::newRow("CNTS")              << "CNTS"    << 0 << 0;
  QTest::newRow("counts")            << "counts"  << 0 << 0;
  QTest::newRow("1/cm")              << "1/cm"    << 0 << 0;   // attenuation map
  QTest::newRow("1CM")               << "1CM"     << 0 << 0;   // (its DICOM code)
  QTest::newRow("Bq")                << "Bq"      << 0 << 0;   // an activity, no concentration
  QTest::newRow("calibrated, CNTS")  << "CNTS"    << 1 << 0;
  QTest::newRow("calibrated, 1/cm")  << "1/cm"    << 1 << 0;
  QTest::newRow("calibrated, none")  << ""        << 1 << 0;
  QTest::newRow("calibrated, kBq")   << "KBQCC"   << 1 << 1;
  QTest::newRow("processed, BQML")   << "BQML"    << 2 << 2;
  QTest::newRow("processed, CNTS")   << "CNTS"    << 2 << 2;
}

void TestMedIOAttributes::ecatCalibrationUnits()
{
  QFETCH(QString, units);
  QFETCH(int, before);
  QFETCH(int, after);

  CECAT7MainHeader header(NULL, CECATMainHeader::ECAT7_Volume16);
  QCOMPARE(header.calibration_Units(), CECAT7MainHeader::Uncalibrated);
  if(before == 1) {
    QVERIFY(header.setAttribute("Units", QString("BQML")));
    QCOMPARE(header.calibration_Units(), CECAT7MainHeader::Calibrated);
  } else if(before == 2) {
    header.setCalibration_Units(CECAT7MainHeader::CalibrationUnits_Processed);
  }

  QVERIFY(header.setAttribute("Units", units.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(units)));
  QCOMPARE(static_cast<int>(header.calibration_Units()), after);

  // linear attenuation coefficients: 1/cm in the field, the DICOM code as attribute
  if(units == "1CM" || units == "1/cm") {
    QCOMPARE(QString(header.data_Units()), QString("1/cm"));
    QCOMPARE(header.attribute("Units").toString(), QString("1CM"));
  }

  // given with the native fields of a file (as the conversions do, the section first):
  // the Calibration_Units of the file are kept, as its units are not changed
  CECAT7MainHeader file(NULL, CECATMainHeader::ECAT7_Volume16);
  QVERIFY(file.updateAttributes(QJsonObject{{"ECAT7", QJsonObject{{"Data_Units", "Bq/ml"}, {"Calibration_Units", 0}}}}));
  QVERIFY(file.updateAttributes(QJsonObject{{"Units", "BQML"}}));
  QCOMPARE(file.calibration_Units(), CECAT7MainHeader::Uncalibrated);
  QCOMPARE(file.attribute("Units").toString(), QString("BQML"));
}

//---------------------------------------------------------------------------------------------
// ECAT7 Recon_Type of the image sub header and the attribute ReconstructionMethod (DICOM
// (0054,1103), e.g. "TOF-PSF-OP-OSEM 2i 5s" of Siemens): the type the parts of the method
// name; a method that names none does not change the type. The header object keeps the
// method as given.

void TestMedIOAttributes::ecatReconstructionMethod_data()
{
  QTest::addColumn<QString>("method");
  QTest::addColumn<int>("type");   // -1: not changed

  QTest::newRow("Siemens DICOM")     << "TOF-PSF-OP-OSEM 2i 5s"   << 7;
  QTest::newRow("Siemens Interfile") << "TOF-PSF-OP-OSEM"         << 7;
  QTest::newRow("UW-OSEM")           << "UW-OSEM"                 << 7;
  QTest::newRow("lower case")        << "op_osem"                 << 7;
  QTest::newRow("MLEM")              << "MLEM 40i"                << 7;
  QTest::newRow("EM")                << "3D EM"                   << 7;
  QTest::newRow("iterative")         << "Iterative"               << 7;
  QTest::newRow("FORE and OSEM")     << "FORE+OSEM"               << 7;
  QTest::newRow("FBP")               << "FBP"                     << 0;
  QTest::newRow("filtered")          << "Filtered Backprojection" << 0;
  QTest::newRow("backprojection")    << "3D-Backprojection"       << 0;
  QTest::newRow("FORE and FBP")      << "FORE/FBP"                << 6;
  QTest::newRow("SSRB")              << "ssrb fbp"                << 4;
  QTest::newRow("MSRB")              << "MSRB"                    << 5;
  QTest::newRow("FAVOR")             << "FAVOR"                   << 3;
  QTest::newRow("RAMP")              << "3D_RAMP"                 << 2;
  // parts of words name nothing
  QTest::newRow("SYSTEM")            << "SYSTEM"                  << -1;
  QTest::newRow("DEMO")              << "DEMO-RECON"              << -1;
  QTest::newRow("BEFORE")            << "BEFORE"                  << -1;
  QTest::newRow("OSEM3D")            << "OSEM3D"                  << -1;
  QTest::newRow("other")             << "MAP-TR"                  << -1;
}

void TestMedIOAttributes::ecatReconstructionMethod()
{
  QFETCH(QString, method);
  QFETCH(int, type);

  // from the default (0) and from another type
  foreach(CECAT7SubHeaderImage::Recon_Type before, QList<CECAT7SubHeaderImage::Recon_Type>()
                                                       << CECAT7SubHeaderImage::FilteredBackProjection
                                                       << CECAT7SubHeaderImage::FourierCPURecon) {
    CECAT7SubHeaderImage header;
    header.setRecon_Type(before);
    QVERIFY(header.setAttribute("ReconstructionMethod", method));
    QCOMPARE(static_cast<int>(header.recon_Type()), type < 0 ? static_cast<int>(before) : type);

    // the method as given, also in a copy and when the attributes are given back
    QCOMPARE(header.attribute("ReconstructionMethod").toString(), method);
    QScopedPointer<CMedIOHeader> copy(header.clone());
    QCOMPARE(copy->attribute("ReconstructionMethod").toString(), method);
    QVERIFY(header.updateAttributes(header.attributes()));
    QCOMPARE(header.attribute("ReconstructionMethod").toString(), method);
    QCOMPARE(static_cast<int>(header.recon_Type()), type < 0 ? static_cast<int>(before) : type);

    // removed: the type stays, the method is the one of the type
    QVERIFY(header.setAttribute("ReconstructionMethod", QJsonValue(QJsonValue::Null)));
    QCOMPARE(static_cast<int>(header.recon_Type()), type < 0 ? static_cast<int>(before) : type);
    CECAT7SubHeaderImage sameType;
    sameType.setRecon_Type(header.recon_Type());
    QCOMPARE(header.attribute("ReconstructionMethod"), sameType.attribute("ReconstructionMethod"));
  }
}

// the method of a reconstruction type, if nothing else is known: 0 (filtered back
// projection) is the value of every header that does not give the type, also of files
// of iterative reconstructions (ecat/pet-dynamic.v: TOF-PSF-OP-OSEM in its DICOM series),
// and gives no attribute
void TestMedIOAttributes::ecatReconstructionType()
{
  const struct { CECAT7SubHeaderImage::Recon_Type type; const char* method; } types[] = {
    { CECAT7SubHeaderImage::FilteredBackProjection, "" }, { CECAT7SubHeaderImage::ForwardProjection3D, "" },
    { CECAT7SubHeaderImage::Ramp3D, "RAMP" },              { CECAT7SubHeaderImage::Favor3D, "FAVOR" },
    { CECAT7SubHeaderImage::SSRB, "SSRB" },                { CECAT7SubHeaderImage::MultiSliceRebinning, "MSRB" },
    { CECAT7SubHeaderImage::FORE, "FORE" },                { CECAT7SubHeaderImage::BasicOsem, "OSEM" },
    { CECAT7SubHeaderImage::CPUReconBase, "" },            { CECAT7SubHeaderImage::IterativeCPURecon, "" },
  };
  for(unsigned i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
    CECAT7SubHeaderImage header;
    header.setRecon_Type(types[i].type);
    const QString method = QString::fromLatin1(types[i].method);
    QCOMPARE(header.attributes().contains("ReconstructionMethod"), method.isEmpty() == false);
    QCOMPARE(header.attribute("ReconstructionMethod").toString(), method);

    // the method of the type gives the type
    if(method.isEmpty() == false) {
      CECAT7SubHeaderImage other;
      QVERIFY(other.setAttribute("ReconstructionMethod", method));
      QCOMPARE(other.recon_Type(), types[i].type);
    }
  }

  // a more precise method is kept until the type of the header is another one
  CECAT7SubHeaderImage header;
  QVERIFY(header.setAttribute("ReconstructionMethod", QString("TOF-PSF-OP-OSEM 2i 5s")));
  QCOMPARE(header.recon_Type(), CECAT7SubHeaderImage::BasicOsem);
  QCOMPARE(header.attribute("ReconstructionMethod").toString(), QString("TOF-PSF-OP-OSEM 2i 5s"));
  header.setRecon_Type(CECAT7SubHeaderImage::FORE);
  QCOMPARE(header.attribute("ReconstructionMethod").toString(), QString("FORE"));

  // the native field wins: given with the attribute of its type (as the conversions
  // do, the section first), the type is not changed
  CECAT7SubHeaderImage file;
  QVERIFY(file.updateAttributes(QJsonObject{{"ECAT7", QJsonObject{{"Recon_Type", 6}}}}));
  QVERIFY(file.updateAttributes(QJsonObject{{"ReconstructionMethod", "FORE"}}));
  QCOMPARE(file.recon_Type(), CECAT7SubHeaderImage::FORE);
}

//---------------------------------------------------------------------------------------------
// ECAT7 -> ECAT7 with the format independent API (main header, volumes): the native
// fields are kept, also values the attributes would not give (a distance scanned that
// is not the length of the image, "processed" values, uncalibrated values in Bq/ml, a
// reconstruction type without a name)

void TestMedIOAttributes::ecatNativeFieldsKept()
{
  for(int variant = 0; variant < 2; variant++) {
    const QString sourceName = m_tmp.filePath(QString("native-%1.v").arg(variant));
    const QString targetName = m_tmp.filePath(QString("native-%1-copy.v").arg(variant));
    const float distance = variant == 0 ? 15.52f : 123.4f;
    const CECAT7MainHeader::Calibration_Units calibration = variant == 0 ? CECAT7MainHeader::Uncalibrated
                                                                       : CECAT7MainHeader::CalibrationUnits_Processed;
    const CECAT7SubHeaderImage::Recon_Type recon = variant == 0 ? CECAT7SubHeaderImage::FilteredBackProjection
                                                                : CECAT7SubHeaderImage::FourierCPURecon;
    const CECAT7MainHeader::Acquisition_Type acquisition = variant == 0 ? CECAT7MainHeader::DynamicEmission
                                                                        : CECAT7MainHeader::EmissionRectilinear;
    {
      CECATFile file(sourceName, CECATMainHeader::ECAT7_Volume16);
      QVERIFY(file.open(QIODevice::WriteOnly));
      CECAT7MainHeader header(&file, CECATMainHeader::ECAT7_Volume16);
      header.setNum_Frames(1);
      header.setNum_Planes(2);
      header.setPlane_Separation(0.2f);
      header.setCalibration_Factor(1.0f);
      header.setData_Units("Bq/ml");
      header.setDistance_Scanned(distance);
      header.setCalibration_Units(calibration);
      header.setAcquisition_Type(acquisition);
      // (the values of an ECAT EXACT HR+, the defaults of the headers written before)
      header.setSerial_Number("1");
      header.setSystem_Type(962);
      header.setTransaxial_FOV(58.3f);
      header.setLwr_True_Thres(350);
      header.setUpr_True_Thres(650);
      header.setBranching_Fraction(1.0f);
      header.setStudy_Description("Created with libmedio v4.1.0");
      QVERIFY(file.writeMainHeader(header));

      CECAT7SubHeaderImage subHeader(&file);
      subHeader.setData_Type(CECATSubHeader::SunShort);
      subHeader.setNum_Dimensions(3);
      subHeader.setX_Dimension(2);
      subHeader.setY_Dimension(2);
      subHeader.setZ_Dimension(2);
      subHeader.setX_Pixel_Size(0.2f);
      subHeader.setY_Pixel_Size(0.2f);
      subHeader.setZ_Pixel_Size(0.2f);
      subHeader.setScale_Factor(1.0f);
      subHeader.setFrame_Duration(60000);
      subHeader.setRecon_Type(recon);
      QVERIFY(file.writeMatrix(QByteArray(16, 0), subHeader, 1));
      file.close();
    }

    QScopedPointer<CMedIOData> source(CMedIODataFactory::create(sourceName));
    QScopedPointer<CMedIOData> target(CMedIODataFactory::createForWriting(targetName, CMedIOData::ECAT));
    QVERIFY(source.isNull() == false && target.isNull() == false);
    QVERIFY(source->open(QIODevice::ReadOnly));
    CMedIOHeader* header = NULL;
    QVERIFY(source->readMainHeader(header, CMedIOData::ECAT));
    QScopedPointer<CMedIOHeader> headerGuard(header);
    QVERIFY(target->open(QIODevice::WriteOnly));
    QVERIFY(target->writeMainHeader(*header));
    CMedIOVolume volume;
    QVERIFY(source->readVolume(volume, 1));
    QVERIFY(target->writeVolume(volume, 1));
    target->close();

    CECATFile written(targetName);
    QVERIFY(written.open(QIODevice::ReadOnly));
    CECATMainHeader* mh = NULL;
    QVERIFY(written.readMainHeader(mh));
    QScopedPointer<CECATMainHeader> mhGuard(mh);
    const CECAT7MainHeader* main = static_cast<const CECAT7MainHeader*>(mh);
    QCOMPARE(main->distance_Scanned(), distance);
    QCOMPARE(main->calibration_Units(), calibration);
    QCOMPARE(QString(main->data_Units()), QString("Bq/ml"));
    QCOMPARE(main->acquisition_Type(), acquisition);
    QCOMPARE(QString(main->serial_Number()), QString("1"));
    QCOMPARE(static_cast<int>(main->system_Type()), 962);
    QCOMPARE(main->transaxial_FOV(), 58.3f);
    QCOMPARE(static_cast<int>(main->lwr_True_Thres()), 350);
    QCOMPARE(static_cast<int>(main->upr_True_Thres()), 650);
    QCOMPARE(main->branching_Fraction(), 1.0f);
    QCOMPARE(QString(main->study_Description()), QString("Created with libmedio v4.1.0"));

    QByteArray* data = NULL;
    CECATSubHeader* sh = NULL;
    QVERIFY(written.readMatrix(data, sh, 1));
    QScopedPointer<QByteArray> dataGuard(data);
    QScopedPointer<CECATSubHeader> shGuard(sh);
    QCOMPARE(static_cast<const CECAT7SubHeaderImage*>(sh)->recon_Type(), recon);
  }
}

//---------------------------------------------------------------------------------------------
// The acquisition type of an ECAT7 main header follows the image until it is given

void TestMedIOAttributes::ecatAcquisitionType()
{
  // a new header: the type of the numbers of frames and gates and of the units
  CECAT7MainHeader header;
  QVERIFY(header.hasAcquisition_Type() == false);
  QCOMPARE(header.acquisition_Type(), CECAT7MainHeader::DynamicEmission);
  QVERIFY(header.attributes().value("ECAT7").toObject().contains("Acquisition_Type") == false);
  QVERIFY(header.attributes().contains("SeriesType") == false);
  header.setNum_Frames(1);
  QCOMPARE(header.acquisition_Type(), CECAT7MainHeader::StaticEmission);
  header.setNum_Frames(3);
  QCOMPARE(header.acquisition_Type(), CECAT7MainHeader::DynamicEmission);
  header.setNum_Gates(1);
  QCOMPARE(header.acquisition_Type(), CECAT7MainHeader::DynamicEmission);
  header.setNum_Gates(8);
  QCOMPARE(header.acquisition_Type(), CECAT7MainHeader::GatedEmission);
  header.setNum_Frames(1);
  QCOMPARE(header.acquisition_Type(), CECAT7MainHeader::GatedEmission);
  header.setNum_Gates(1);
  QCOMPARE(header.acquisition_Type(), CECAT7MainHeader::StaticEmission);
  header.setData_Units("1/cm");
  QCOMPARE(header.acquisition_Type(), CECAT7MainHeader::Transmission);
  header.setData_Units("Bq/ml");
  QCOMPARE(header.acquisition_Type(), CECAT7MainHeader::StaticEmission);
  QVERIFY(header.hasAcquisition_Type() == false);

  // copies follow the image as well
  CECAT7MainHeader copy(header);
  CECAT7MainHeader assigned;
  assigned = header;
  QScopedPointer<CMedIOHeader> clone(header.clone());
  copy.setNum_Frames(2);
  assigned.setNum_Frames(2);
  static_cast<CECAT7MainHeader*>(clone.data())->setNum_Frames(2);
  QCOMPARE(copy.acquisition_Type(), CECAT7MainHeader::DynamicEmission);
  QCOMPARE(assigned.acquisition_Type(), CECAT7MainHeader::DynamicEmission);
  QCOMPARE(static_cast<CECAT7MainHeader*>(clone.data())->acquisition_Type(), CECAT7MainHeader::DynamicEmission);

  // a given type is kept, whatever the image is
  header.setAcquisition_Type(CECAT7MainHeader::DynamicEmission);
  QVERIFY(header.hasAcquisition_Type());
  header.setNum_Frames(1);
  header.setData_Units("1/cm");
  QCOMPARE(header.acquisition_Type(), CECAT7MainHeader::DynamicEmission);
  QCOMPARE(header.attributes().value("ECAT7").toObject().value("Acquisition_Type").toInt(-1), 4);
  CECAT7MainHeader given(header);
  given.setNum_Gates(4);
  QCOMPARE(given.acquisition_Type(), CECAT7MainHeader::DynamicEmission);
  assigned = header;
  assigned.setNum_Gates(4);
  QCOMPARE(assigned.acquisition_Type(), CECAT7MainHeader::DynamicEmission);

  // the native field of the attributes is a given type
  CECAT7MainHeader native;
  QVERIFY(native.updateAttributes(QJsonObject{{"ECAT7", QJsonObject{{"Acquisition_Type", 7}}}}));
  QVERIFY(native.hasAcquisition_Type());
  native.setNum_Frames(1);
  QCOMPARE(native.acquisition_Type(), CECAT7MainHeader::EmissionRectilinear);
}

// A new ECAT7 main header and the header of a volume give nothing that is not known:
// the fields that are read as attributes of the image are empty or 0, not the values
// of an ECAT EXACT HR+ or a note about the program

void TestMedIOAttributes::ecatNoPlaceholders()
{
  const QStringList unknown = QStringList() << "DeviceSerialNumber" << "StudyDescription" << "EnergyWindowLowerLimit"
                                            << "EnergyWindowUpperLimit";
  CECAT7MainHeader header(NULL, CECATMainHeader::ECAT7_Volume16);
  QCOMPARE(QString(header.serial_Number()), QString());
  QCOMPARE(QString(header.study_Description()), QString());
  QCOMPARE(static_cast<int>(header.lwr_True_Thres()), 0);
  QCOMPARE(static_cast<int>(header.upr_True_Thres()), 0);
  foreach(const QString& key, unknown)
    QVERIFY2(header.attributes().contains(key) == false, qPrintable(key));

  // the main header of a volume: also no scanner model and no positron fraction, and
  // the width of the image as transaxial field of view
  const int nx = 8, ny = 6, nz = 4;
  CMedIOVolume volume;
  QVERIFY(volume.setData(nx, ny, nz, CMedIOVolume::Float32, QByteArray(nx * ny * nz * 4, '\0')));
  const double affine[3][4] = { { -3.3, 0.0, 0.0, 10.0 }, { 0.0, -3.3, 0.0, 10.0 }, { 0.0, 0.0, 2.0, 0.0 } };
  volume.setAffine(affine);
  CMedIOHeader* made = NULL;
  QVERIFY(CMedIOData::mainHeaderFromVolume(volume, CMedIOData::ECAT, 1, made) && made != NULL);
  QScopedPointer<CMedIOHeader> guard(made);
  CECAT7MainHeader* main = static_cast<CECAT7MainHeader*>(made);
  const QJsonObject attributes = main->attributes();
  foreach(const QString& key, QStringList(unknown) << "ManufacturerModelName" << "RadionuclidePositronFraction"
                                                   << "Radiopharmaceutical" << "RadionuclideCodeSequence")
    QVERIFY2(attributes.contains(key) == false, qPrintable(key));
  QCOMPARE(static_cast<int>(main->system_Type()), 0);
  QCOMPARE(main->branching_Fraction(), 0.0f);
  QCOMPARE(main->calibration_Factor(), 1.0f);
  QCOMPARE(main->transaxial_FOV(), static_cast<float>(nx * 3.3 / 10.0));
  QCOMPARE(main->distance_Scanned(), static_cast<float>(nz * 2.0 / 10.0));

  // the diameter of the reconstruction (mm) is the transaxial field of view (cm) for the
  // zoom 1; it is not an attribute of a header without file, which has no zoom (see
  // ecatReconstructionDiameter())
  QVERIFY(main->setAttribute("ReconstructionDiameter", 693.0));
  QCOMPARE(main->transaxial_FOV(), 69.3f);
  QVERIFY(main->attributes().contains("ReconstructionDiameter") == false);
  QVERIFY(main->setAttribute("ReconstructionDiameter", QJsonValue(QJsonValue::Null)));
  QCOMPARE(main->transaxial_FOV(), 69.3f);

  // given with the attributes they are stored
  QVERIFY(header.updateAttributes(QJsonObject{{"DeviceSerialNumber", "4711"}, {"StudyDescription", "study"},
                                              {"EnergyWindowLowerLimit", 435}, {"EnergyWindowUpperLimit", 585}}));
  QCOMPARE(QString(header.serial_Number()), QString("4711"));
  QCOMPARE(QString(header.study_Description()), QString("study"));
  QCOMPARE(static_cast<int>(header.lwr_True_Thres()), 435);
  QCOMPARE(static_cast<int>(header.upr_True_Thres()), 585);
}

// The diameter of the reconstruction (mm) of an ECAT7 file: the transaxial field of view
// (cm) of the main header divided by the zoom of the image sub headers. Not without one
// of them, not with different zooms, and not if it is just the width of the images
// (which is what libmedio writes for an image without diameter). The files made from it
// have the same field of view again.

namespace {

struct EcatFields
{
  float fov;
  QList<double> zooms;
  bool valid;
};

EcatFields ecatFields(const QString& name)
{
  EcatFields fields = { 0.0f, QList<double>(), false };
  CECATFile file(name);
  if(file.open(QIODevice::ReadOnly) == false)
    return fields;
  CECATMainHeader* mh = NULL;
  if(file.readMainHeader(mh) == false || mh == NULL)
    return fields;
  QScopedPointer<CECATMainHeader> guard(mh);
  fields.fov = static_cast<const CECAT7MainHeader*>(mh)->transaxial_FOV();
  foreach(short frame, file.frameNumbers()) {
    CECATSubHeader* sh = NULL;
    if(file.readSubHeader(sh, frame) == false || sh == NULL)
      return fields;
    fields.zooms << static_cast<const CECAT7SubHeaderImage*>(sh)->recon_Zoom();
    delete sh;
  }
  fields.valid = true;
  return fields;
}

QJsonObject attributesOf(const QString& name)
{
  QJsonObject attributes;
  QScopedPointer<CMedIOData> file(CMedIODataFactory::create(name));
  if(file.isNull() || file->open(QIODevice::ReadOnly) == false || file->readAttributes(attributes) == false)
    return QJsonObject();
  return attributes;
}

// all frames of a file into a file of another format, frame by frame
bool convertFrames(const QString& sourceName, const QString& targetName, CMedIOData::Format format)
{
  QScopedPointer<CMedIOData> source(CMedIODataFactory::create(sourceName));
  QScopedPointer<CMedIOData> target(CMedIODataFactory::createForWriting(targetName, format));
  if(source.isNull() || target.isNull() || source->open(QIODevice::ReadOnly) == false)
    return false;
  CMedIOHeader* header = NULL;
  if(source->readMainHeader(header, format) == false)
    return false;
  QScopedPointer<CMedIOHeader> guard(header);
  if(target->open(QIODevice::WriteOnly) == false || target->writeMainHeader(*header) == false)
    return false;
  const QList<short> numbers = source->frameNumbers();
  for(int f = 0; f < numbers.size(); f++) {
    CMedIOVolume volume;
    if(source->readVolume(volume, numbers.at(f)) == false || target->writeVolume(volume, short(f + 1)) == false)
      return false;
  }
  target->close();
  return true;
}

} // namespace

void TestMedIOAttributes::ecatReconstructionDiameter_data()
{
  QTest::addColumn<float>("fov");               // cm
  QTest::addColumn<QList<double> >("zooms");    // of the frames
  QTest::addColumn<double>("diameter");         // mm, 0: none

  // (the images are 2 voxels of 2 mm wide)
  QTest::newRow("zoom 1") << 69.3221f << (QList<double>() << 1.0) << 693.221;
  QTest::newRow("zoom 2") << 69.3f << (QList<double>() << 2.0) << 346.5;
  QTest::newRow("zoom 2.5, two frames") << 58.3f << (QList<double>() << 2.5 << 2.5) << 233.2;
  QTest::newRow("different zooms") << 69.3f << (QList<double>() << 1.0 << 2.0) << 0.0;
  QTest::newRow("no zoom") << 69.3f << (QList<double>() << 0.0) << 0.0;
  QTest::newRow("no field of view") << 0.0f << (QList<double>() << 1.0) << 0.0;
  QTest::newRow("width of the image") << 0.4f << (QList<double>() << 1.0) << 0.0;
  QTest::newRow("width of the image, zoom 2") << 0.8f << (QList<double>() << 2.0) << 0.0;
}

void TestMedIOAttributes::ecatReconstructionDiameter()
{
  QFETCH(float, fov);
  QFETCH(QList<double>, zooms);
  QFETCH(double, diameter);

  const QString base = m_tmp.filePath(QString("diameter-%1").arg(QString(QTest::currentDataTag()).replace(' ', '_').remove(',')));
  const QString name = base + ".v";
  const float width = 0.4f;
  {
    CECATFile file(name, CECATMainHeader::ECAT7_Volume16);
    QVERIFY(file.open(QIODevice::WriteOnly));
    CECAT7MainHeader header(&file, CECATMainHeader::ECAT7_Volume16);
    header.setNum_Planes(2);
    header.setPlane_Separation(0.2f);
    header.setCalibration_Factor(1.0f);
    header.setData_Units("Bq/ml");
    header.setTransaxial_FOV(fov);
    // a header without file has no zoom
    QVERIFY(header.attributes().contains("ReconstructionDiameter") == false);
    QVERIFY(file.writeMainHeader(header));

    CECAT7SubHeaderImage subHeader(&file);
    subHeader.setData_Type(CECATSubHeader::SunShort);
    subHeader.setNum_Dimensions(3);
    subHeader.setX_Dimension(2);
    subHeader.setY_Dimension(2);
    subHeader.setZ_Dimension(2);
    subHeader.setX_Pixel_Size(0.2f);
    subHeader.setY_Pixel_Size(0.2f);
    subHeader.setZ_Pixel_Size(0.2f);
    subHeader.setScale_Factor(1.0f);
    subHeader.setFrame_Duration(60000);
    for(int f = 0; f < zooms.size(); f++) {
      subHeader.setRecon_Zoom(static_cast<float>(zooms.at(f)));
      subHeader.setFrame_Start_Time(60000 * f);
      QVERIFY(file.writeMatrix(QByteArray(16, 0), subHeader, f + 1));
    }
    file.close();
  }

  // the attribute of the file and of its main header
  const QJsonObject attributes = attributesOf(name);
  QVERIFY(attributes.isEmpty() == false);
  {
    CECATFile file(name);
    QVERIFY(file.open(QIODevice::ReadOnly));
    CECATMainHeader* mh = NULL;
    QVERIFY(file.readMainHeader(mh) && mh != NULL);
    QScopedPointer<CECATMainHeader> guard(mh);
    QCOMPARE(mh->attribute("ReconstructionDiameter"), attributes.value("ReconstructionDiameter"));
    // (a copy that belongs to no file has none)
    CECAT7MainHeader copy(*static_cast<const CECAT7MainHeader*>(mh));
    copy.setMedIOData(NULL);
    QVERIFY(copy.attributes().contains("ReconstructionDiameter") == false);
  }
  if(diameter > 0.0)
    QCOMPARE(attributes.value("ReconstructionDiameter").toDouble(), diameter);
  else
    QVERIFY(attributes.contains("ReconstructionDiameter") == false);

  // ECAT7 -> ECAT7 and ECAT7 -> NIfTI -> ECAT7 (also with CNIFTIConverter): the fields
  // of the file are kept
  QStringList same;
  same << base + "-copy.v";
  QVERIFY(convertFrames(name, same.last(), CMedIOData::ECAT));
  QVERIFY(convertFrames(name, base + ".nii", CMedIOData::NIFTI));
  QCOMPARE(attributesOf(base + ".nii").value("ReconstructionDiameter"), attributes.value("ReconstructionDiameter"));
  same << base + "-nifti.v";
  QVERIFY(convertFrames(base + ".nii", same.last(), CMedIOData::ECAT));
  same << base + "-converter.v";
  QString error;
  QVERIFY2(CNIFTIConverter::niftiToEcat(base + ".nii", same.last(), &error), qPrintable(error));
  foreach(const QString& file, same) {
    const EcatFields fields = ecatFields(file);
    QVERIFY2(fields.valid, qPrintable(file));
    QVERIFY2(fields.fov == fov, qPrintable(file));
    QVERIFY2(fields.zooms.size() == zooms.size(), qPrintable(file));
    for(int f = 0; f < zooms.size(); f++)
      QVERIFY2(fields.zooms.at(f) == static_cast<float>(zooms.at(f)), qPrintable(file));
    QVERIFY2(attributesOf(file).value("ReconstructionDiameter") == attributes.value("ReconstructionDiameter"), qPrintable(file));
  }

  // ECAT7 -> Interfile -> ECAT7: the header has the diameter, and the file made from it
  // the field of view of this diameter for its zoom 1 (Interfile files as libmedio
  // writes them have no zoom); without diameter it is the width of the image
  // (the image file of the header is the file with its name and the suffix .v)
  const QString hvName = base + "-interfile.hv";
  QVERIFY(convertFrames(name, hvName, CMedIOData::Interfile));
  QFile hv(hvName);
  QVERIFY(hv.open(QIODevice::ReadOnly));
  const QByteArray text = hv.readAll();
  QCOMPARE(text.contains("%reconstruction diameter (mm)"), diameter > 0.0);
  QCOMPARE(attributesOf(hvName).value("ReconstructionDiameter"), attributes.value("ReconstructionDiameter"));
  QVERIFY(convertFrames(hvName, base + "-hv.v", CMedIOData::ECAT));
  const EcatFields back = ecatFields(base + "-hv.v");
  QVERIFY(back.valid);
  QCOMPARE(back.zooms.size(), zooms.size());
  foreach(double zoom, back.zooms)
    QCOMPARE(zoom, 1.0);
  QCOMPARE(back.fov, diameter > 0.0 ? static_cast<float>(diameter / 10.0) : width);
  QCOMPARE(attributesOf(base + "-hv.v").value("ReconstructionDiameter"), attributes.value("ReconstructionDiameter"));
}

// The attributes for an ECAT7 main header that is written with sub headers of a zoom:
// the diameter of the reconstruction times the zoom gives the field of view

void TestMedIOAttributes::ecatReconstructionDiameterWritten()
{
  const QJsonObject zoom2{{"ECAT7", QJsonObject{{"Recon_Zoom", 2.0}}}};
  struct { QJsonObject main; QJsonObject frame; double zoom; double fov; } cases[] = {
    // (field of view in cm, 0: not set)
    { QJsonObject{{"ReconstructionDiameter", 346.5}}, QJsonObject(), 1.0, 34.65 },
    { QJsonObject{{"ReconstructionDiameter", 346.5}}, QJsonObject(), 2.0, 69.3 },
    { QJsonObject{{"ReconstructionDiameter", 346.5}}, zoom2, 1.0, 69.3 },             // the native zoom of the frame
    { QJsonObject{{"ReconstructionDiameter", 346.5}}, QJsonObject(), 0.0, 34.65 },    // no zoom: 1
    { QJsonObject{{"ReconstructionDiameter", 0.0}}, QJsonObject(), 1.0, 0.0 },        // no diameter
    { QJsonObject{{"ReconstructionDiameter", -1.0}}, zoom2, 1.0, 0.0 },
    { QJsonObject{{"PatientID", "id"}}, zoom2, 1.0, 0.0 },
    // the native field the diameter was read from is kept exactly
    { QJsonObject{{"ReconstructionDiameter", 346.6105}, {"ECAT7", QJsonObject{{"Transaxial_FOV", 69.3221}}}}, zoom2, 1.0, 69.3221 },
    // another diameter than the one of the native field is set
    { QJsonObject{{"ReconstructionDiameter", 500.0}, {"ECAT7", QJsonObject{{"Transaxial_FOV", 69.3221}}}}, zoom2, 1.0, 100.0 },
  };

  for(size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    const QByteArray row = QByteArray::number(static_cast<int>(i));
    const QJsonObject attributes = MedIOHeaderMapping::ecatMainAttributes(cases[i].main, cases[i].frame, cases[i].zoom);
    CECAT7MainHeader header(NULL, CECATMainHeader::ECAT7_Volume16);
    header.setTransaxial_FOV(0.0f);
    MedIOHeaderMapping::transfer(attributes, header);
    QVERIFY2(header.transaxial_FOV() == static_cast<float>(cases[i].fov), row.constData());
    // (nothing else is changed, and a diameter that is none is not kept either)
    QVERIFY2(attributes.value("PatientID") == cases[i].main.value("PatientID"), row.constData());
    QVERIFY2(attributes.value("ECAT7") == cases[i].main.value("ECAT7"), row.constData());
    QVERIFY2(header.attributes().contains("ReconstructionDiameter") == false, row.constData());
  }
}

// Files written matrix by matrix: the type of the file is the one of the matrices
// written so far (the main header is written first, when their number is not known)

void TestMedIOAttributes::ecatAcquisitionTypeOfFile_data()
{
  QTest::addColumn<int>("frames");
  QTest::addColumn<int>("gates");
  QTest::addColumn<QByteArray>("units");
  QTest::addColumn<int>("given");
  QTest::addColumn<int>("expected");

  QTest::newRow("one frame") << 1 << 1 << QByteArray("Bq/ml") << -1 << 3;
  QTest::newRow("two frames") << 2 << 1 << QByteArray("Bq/ml") << -1 << 4;
  QTest::newRow("five frames") << 5 << 1 << QByteArray("Bq/ml") << -1 << 4;
  QTest::newRow("gates") << 1 << 4 << QByteArray("Bq/ml") << -1 << 5;
  QTest::newRow("frames and gates") << 2 << 2 << QByteArray("Bq/ml") << -1 << 5;
  QTest::newRow("no units") << 1 << 1 << QByteArray() << -1 << 3;
  QTest::newRow("attenuation map") << 1 << 1 << QByteArray("1/cm") << -1 << 2;
  QTest::newRow("given, one frame") << 1 << 1 << QByteArray("Bq/ml") << 4 << 4;
  QTest::newRow("given, two frames") << 2 << 1 << QByteArray("Bq/ml") << 3 << 3;
  QTest::newRow("given, attenuation map") << 1 << 1 << QByteArray("1/cm") << 3 << 3;
  QTest::newRow("undefined given") << 1 << 1 << QByteArray("Bq/ml") << 0 << 0;
}

static int acquisitionTypeOfFile(const QString& name)
{
  CECATFile file(name);
  CECATMainHeader* mh = NULL;
  if(file.open(QIODevice::ReadOnly) == false || file.readMainHeader(mh) == false || mh == NULL)
    return -1;
  QScopedPointer<CECATMainHeader> guard(mh);
  const CECAT7MainHeader* main = static_cast<const CECAT7MainHeader*>(mh);
  return main->hasAcquisition_Type() ? static_cast<int>(main->acquisition_Type()) : -2;
}

void TestMedIOAttributes::ecatAcquisitionTypeOfFile()
{
  QFETCH(int, frames);
  QFETCH(int, gates);
  QFETCH(QByteArray, units);
  QFETCH(int, given);
  QFETCH(int, expected);

  const QString name = m_tmp.filePath(QString("acquisition-%1.v").arg(QString(QTest::currentDataTag()).replace(' ', '_').remove(',')));
  {
    CECATFile file(name, CECATMainHeader::ECAT7_Volume16);
    QVERIFY(file.open(QIODevice::WriteOnly));
    CECAT7MainHeader header(&file, CECATMainHeader::ECAT7_Volume16);
    header.setNum_Planes(2);
    header.setPlane_Separation(0.2f);
    header.setCalibration_Factor(1.0f);
    header.setData_Units(units.constData());
    if(given >= 0)
      header.setAcquisition_Type(static_cast<CECAT7MainHeader::Acquisition_Type>(given));
    QVERIFY(file.writeMainHeader(header));

    CECAT7SubHeaderImage subHeader(&file);
    subHeader.setData_Type(CECATSubHeader::SunShort);
    subHeader.setNum_Dimensions(3);
    subHeader.setX_Dimension(2);
    subHeader.setY_Dimension(2);
    subHeader.setZ_Dimension(2);
    subHeader.setX_Pixel_Size(0.2f);
    subHeader.setY_Pixel_Size(0.2f);
    subHeader.setZ_Pixel_Size(0.2f);
    subHeader.setScale_Factor(1.0f);
    subHeader.setFrame_Duration(60000);
    for(int frame = 1; frame <= frames; frame++) {
      for(int gate = 1; gate <= gates; gate++) {
        QVERIFY(file.writeMatrix(QByteArray(16, 0), subHeader, frame, 1, gate));

        // what is in the file after every matrix
        const bool first = (frame == 1 && gate == 1);
        const int soFar = given >= 0 ? given : units == "1/cm" ? 2 : gate > 1 || (gates > 1 && frame > 1) ? 5 : first ? 3 : 4;
        file.flush();
        QCOMPARE(acquisitionTypeOfFile(name), soFar);
      }
    }
    file.close();
  }
  QCOMPARE(acquisitionTypeOfFile(name), expected);

  // ECAT7 -> ECAT7 with the format independent API: the type of the file is kept,
  // also if only its first frame is written
  const QString copyName = name + ".copy.v";
  QScopedPointer<CMedIOData> source(CMedIODataFactory::create(name));
  QScopedPointer<CMedIOData> target(CMedIODataFactory::createForWriting(copyName, CMedIOData::ECAT));
  QVERIFY(source.isNull() == false && target.isNull() == false);
  QVERIFY(source->open(QIODevice::ReadOnly));
  CMedIOHeader* header = NULL;
  QVERIFY(source->readMainHeader(header, CMedIOData::ECAT));
  QScopedPointer<CMedIOHeader> headerGuard(header);
  QVERIFY(target->open(QIODevice::WriteOnly));
  QVERIFY(target->writeMainHeader(*header));
  CMedIOVolume volume;
  QVERIFY(source->readVolume(volume, 1));
  QVERIFY(target->writeVolume(volume, 1));
  target->close();
  QCOMPARE(acquisitionTypeOfFile(copyName), expected);
}

// The DICOM series type and the acquisition type

void TestMedIOAttributes::ecatSeriesType_data()
{
  QTest::addColumn<QJsonValue>("seriesType");
  QTest::addColumn<int>("acquisitionType");   // -1: not set by the series type
  QTest::addColumn<QJsonValue>("read");       // the series type of the header then

  const QJsonValue wholeBody(QJsonArray{"WHOLE BODY", "IMAGE"});
  QTest::newRow("static") << QJsonValue(QJsonArray{"STATIC", "IMAGE"}) << 3 << QJsonValue(QJsonArray{"STATIC", "IMAGE"});
  QTest::newRow("dynamic") << QJsonValue(QJsonArray{"DYNAMIC", "IMAGE"}) << 4 << QJsonValue(QJsonArray{"DYNAMIC", "IMAGE"});
  QTest::newRow("gated") << QJsonValue(QJsonArray{"GATED", "IMAGE"}) << 5 << QJsonValue(QJsonArray{"GATED", "IMAGE"});
  QTest::newRow("whole body") << wholeBody << 3 << wholeBody;
  QTest::newRow("reprojection") << QJsonValue(QJsonArray{"WHOLE BODY", "REPROJECTION"}) << 3
                                << QJsonValue(QJsonArray{"WHOLE BODY", "REPROJECTION"});
  QTest::newRow("one value") << QJsonValue(QJsonArray{"DYNAMIC"}) << 4 << QJsonValue(QJsonArray{"DYNAMIC"});
  QTest::newRow("lower case") << QJsonValue(QJsonArray{"whole body", "image"}) << 3 << QJsonValue(QJsonArray{"whole body", "image"});
  QTest::newRow("unknown") << QJsonValue(QJsonArray{"TOMOGRAPHIC", "IMAGE"}) << -1 << QJsonValue(QJsonArray{"TOMOGRAPHIC", "IMAGE"});
  QTest::newRow("empty") << QJsonValue(QJsonArray()) << -1 << QJsonValue(QJsonArray());
}

void TestMedIOAttributes::ecatSeriesType()
{
  QFETCH(QJsonValue, seriesType);
  QFETCH(int, acquisitionType);
  QFETCH(QJsonValue, read);

  // the series type wins over the image: two frames and gates, an attenuation map
  CECAT7MainHeader header(NULL, CECATMainHeader::ECAT7_Volume16);
  header.setNum_Frames(acquisitionType == 4 ? 1 : 2);
  header.setNum_Gates(acquisitionType == 5 ? 1 : 2);
  header.setData_Units("1/cm");
  header.setAttribute("SeriesType", seriesType);
  QCOMPARE(header.hasAcquisition_Type(), acquisitionType >= 0);
  QCOMPARE(static_cast<int>(header.acquisition_Type()), acquisitionType >= 0 ? acquisitionType : 2);
  // (the attribute is kept as given, as long as the type is the one it gives)
  QCOMPARE(header.attribute("SeriesType"), read);

  if(acquisitionType < 0)
    return;

  // another type: its series type
  header.setAcquisition_Type(acquisitionType == 4 ? CECAT7MainHeader::StaticEmission : CECAT7MainHeader::DynamicEmission);
  QCOMPARE(header.attribute("SeriesType"),
           QJsonValue(QJsonArray{acquisitionType == 4 ? "STATIC" : "DYNAMIC", "IMAGE"}));
  header.setAcquisition_Type(CECAT7MainHeader::Transmission);
  QVERIFY(header.attributes().contains("SeriesType") == false);

  // the native field wins: given with the series type of its type (as the conversions
  // do, the section first), it is not changed; another series type changes it
  CECAT7MainHeader file(NULL, CECATMainHeader::ECAT7_Volume16);
  QVERIFY(file.updateAttributes(QJsonObject{{"ECAT7", QJsonObject{{"Acquisition_Type", acquisitionType}}}}));
  QVERIFY(file.updateAttributes(QJsonObject{{"SeriesType", file.attribute("SeriesType")}}));
  QCOMPARE(static_cast<int>(file.acquisition_Type()), acquisitionType);

  // sinograms have no series type
  CECAT7MainHeader sinogram(NULL, CECATMainHeader::ECAT7_Sinogram3D_16);
  sinogram.setAcquisition_Type(static_cast<CECAT7MainHeader::Acquisition_Type>(acquisitionType));
  QVERIFY(sinogram.attributes().contains("SeriesType") == false);
}

//---------------------------------------------------------------------------------------------
// Philips: attributes of the test datasets (exported by ROVER from the DICOM
// series), compared with the DICOM series (pydicom) and with the times of the
// ECAT7 file of the same export (nibabel; both UTC)

void TestMedIOAttributes::philipsAttributes_data()
{
  QTest::addColumn<QString>("file");
  QTest::addColumn<QString>("ecat");
  QTest::addColumn<QString>("dicom");

  QTest::newRow("pet-static.img")  << "philips/pet-static.img" << "ecat/pet-static.v" << "dicom/pet-static";
  QTest::newRow("pet-static.syn")  << "philips/pet-static.syn" << "ecat/pet-static.v" << "dicom/pet-static";
  QTest::newRow("pet-dynamic.img") << "philips/pet-dynamic.img" << "ecat/pet-dynamic.v" << "dicom/pet-dynamic";
  QTest::newRow("pet-dynamic.syn") << "philips/pet-dynamic.syn" << "ecat/pet-dynamic.v" << "dicom/pet-dynamic";
}

void TestMedIOAttributes::philipsAttributes()
{
  QFETCH(QString, file);
  QFETCH(QString, ecat);
  QFETCH(QString, dicom);

  const QJsonObject original = expectedValues(dicom)["attributes"].toObject();
  const QJsonObject ecatValues = expectedValues(ecat)["attributes"].toObject();
  QVERIFY(original.isEmpty() == false && ecatValues.isEmpty() == false);

  CPhilipsFile philips(medioTestDataDir() + "/" + file);
  QVERIFY(philips.open(QIODevice::ReadOnly));
  CPhilipsMainHeader* mh = NULL;
  QVERIFY(philips.readMainHeader(mh));
  QScopedPointer<CPhilipsMainHeader> mhGuard(mh);

  const QJsonObject main = mh->attributes();
  COMPARE_ATTRIBUTES(main, original["main"].toObject(),
                   QStringList() << "PatientName" << "PatientID" << "PatientBirthDate" << "PatientSex"
                                 << "PatientSize" << "PatientWeight" << "Radiopharmaceutical"
                                 << "RadionuclideTotalDose" << "RadionuclideHalfLife");
  COMPARE_ATTRIBUTES(main, ecatValues["main"].toObject(),
                   QStringList() << "AcquisitionDateTime" << "RadiopharmaceuticalStartDateTime");

  // native fields in the units of Philips, without the fields describing the image data
  const QJsonObject native = main["Philips"].toObject();
  QCOMPARE(native["weight"].toDouble(), main["PatientWeight"].toDouble() * 1000.0);           // g
  QCOMPARE(native["height"].toDouble(), main["PatientSize"].toDouble() * 1000.0);             // mm
  QVERIFY(qAbs(native["activity"].toDouble() * 1.0e6 / main["RadionuclideTotalDose"].toDouble() - 1.0) < 1e-6);  // MBq
  QVERIFY(qAbs(native["halfLife"].toDouble() * 60.0 / main["RadionuclideHalfLife"].toDouble() - 1.0) < 1e-6);    // min
  foreach(const QString& field, QStringList() << "file_fmt" << "filtyp" << "nslice" << "nframe" << "dmax" << "slcthk")
    QVERIFY2(native.contains(field) == false, qPrintable(field));

  // frames (first slice)
  const QJsonArray originalFrames = original["frames"].toArray();
  const QList<short> frames = philips.frameNumbers();
  QCOMPARE(frames.size(), originalFrames.size());
  for(int i=0; i < frames.size(); i++) {
    CPhilipsSubHeader* sh = NULL;
    QVERIFY(philips.readSubHeader(sh, frames[i], -1));
    QScopedPointer<CPhilipsSubHeader> shGuard(sh);
    const QJsonObject frame = sh->attributes();
    COMPARE_ATTRIBUTES(frame, originalFrames[i].toObject(), QStringList() << "ActualFrameDuration");
    QVERIFY(frame["Philips"].toObject().contains("suvscl") == false);
  }
}

//---------------------------------------------------------------------------------------------
// Philips: attributes written into a main header

void TestMedIOAttributes::philipsWrite()
{
  CPhilipsMainHeader header(NULL, CPhilipsMainHeader::Image);
  QJsonObject changes;
  changes["PatientName"] = QString("Doe^Jane");
  changes["PatientBirthDate"] = QString("1980-02-29");
  changes["PatientSex"] = QString("O");
  changes["PatientSize"] = 1.82;
  changes["PatientWeight"] = 71.5;
  changes["PatientPosition"] = QString("FFP");
  changes["AcquisitionDateTime"] = QString("2026-06-03T19:04:56+02:00");
  changes["RadiopharmaceuticalRoute"] = QString("intravenous");
  changes["RadionuclideTotalDose"] = 250.5e6;
  changes["RadionuclideHalfLife"] = 6586.2;
  changes["RadionuclideCodeSequence"] = QJsonObject{{"CodeValue", "C-111A1"}, {"CodingSchemeDesignator", "SRT"},
                                                    {"CodeMeaning", "^18^Fluorine"}};
  changes["SeriesNumber"] = 3;
  QVERIFY(header.updateAttributes(changes));

  // the native fields in the units of Philips
  QCOMPARE(header.height(), static_cast<short>(1820));
  QCOMPARE(header.weight(), 71500);
  QCOMPARE(header.activity(), 250.5f);
  QCOMPARE(header.halfLife(), 109.77f);
  QCOMPARE(header.sex(), 'O');
  QCOMPARE(header.bthyr(), static_cast<short>(1980));
  QCOMPARE(header.bthmo(), static_cast<short>(2));
  QCOMPARE(header.bthday(), static_cast<short>(29));
  QCOMPARE(header.orient_hf(), CPhilipsMainHeader::Feet_First);
  QCOMPARE(header.orient_ps(), CPhilipsMainHeader::Prone);
  QCOMPARE(header.route(), CPhilipsMainHeader::Intravenous);
  QCOMPARE(static_cast<qint64>(header.acq_date_time()), Q_INT64_C(1780506296));
  QCOMPARE(QString(header.isotope_code_value()), QString("C-111A1"));
  QCOMPARE(QString(header.Dpat_name()), QString("Doe^Jane"));

  // read back: DICOM units and texts
  const QJsonObject json = header.attributes();
  QCOMPARE(json["PatientSize"].toDouble(), 1.82);
  QCOMPARE(json["PatientWeight"].toDouble(), 71.5);
  QCOMPARE(json["RadionuclideTotalDose"].toDouble(), 250.5e6);
  QCOMPARE(json["RadionuclideHalfLife"].toDouble(), 6586.2);
  QCOMPARE(json["RadiopharmaceuticalRoute"].toString(), QString("Intravenous"));
  QCOMPARE(json["AcquisitionDateTime"].toString(), QString("2026-06-03T17:04:56Z"));
  QCOMPARE(json["RadionuclideCodeSequence"].toObject(), changes["RadionuclideCodeSequence"].toObject());

  // values Philips cannot store are kept in the object
  QVERIFY(header.setAttribute("RadiopharmaceuticalRoute", QString("Intranasal")));
  QCOMPARE(header.route(), CPhilipsMainHeader::UndefinedRoute);
  QCOMPARE(header.attribute("RadiopharmaceuticalRoute").toString(), QString("Intranasal"));
  QVERIFY(header.setAttribute("PatientWeight", 1.0e9));   // does not fit into the gram field
  QCOMPARE(header.weight(), 0);
  QCOMPARE(header.attribute("PatientWeight").toDouble(), 1.0e9);

  // native fields
  QVERIFY(header.updateAttributes(QJsonObject{{"Philips", QJsonObject{{"dep_acq_date", 20260603}}}}));
  QCOMPARE(header.dep_acq_date(), 20260603);
  QVERIFY(header.updateAttributes(QJsonObject{{"Philips", QJsonObject{{"postflt_type", 3}}}}));
  QCOMPARE(header.postflt_type(), CPhilipsMainHeader::PET3D_PostFlt);
  QVERIFY(header.updateAttributes(QJsonObject{{"Philips", QJsonObject{{"nslice", 3}}}}) == false);
}

//---------------------------------------------------------------------------------------------
// microPET: attributes of a synthetic header (the units are given by the header)

static bool writeConcordeHeader(const QString& path, int doseUnits, const QByteArray& genus = QByteArray())
{
  QFile header(path + ".hdr");
  if(header.open(QIODevice::WriteOnly | QIODevice::Text) == false)
    return false;

  QTextStream h(&header);
  h << "# synthetic microPET header (libmedio test)\n"
    << "model 2000\n"
    << "institution Test Institute\n"
    << "file_type 5\n"
    << "total_frames 2\n"
    << "isotope F-18\n"
    << "isotope_half_life 6586.2\n"
    << "isotope_branching_fraction 0.9673\n"
    << "lld 350\n"
    << "uld 650\n"
    << "data_type 2\n"
    << "x_dimension 4\n"
    << "y_dimension 3\n"
    << "z_dimension 2\n"
    << "calibration_units 2\n"
    << "calibration_factor 1000\n"
    << "operator Operator Name\n"
    << "study Study of the test images\n"
    << "study_identifier S-1\n"
    << "scan_time Wed Jun 3 19:04:56 2026\n"
    << "injected_compound FDG\n"
    << "dose_units " << doseUnits << "\n"
    << "dose 2\n"
    << "injection_time Wed Jun 3 17:40:00 2026\n"
    << "subject_identifier mouse-7\n"
    << "subject_orientation 4\n"
    << "subject_length_units 2\n"
    << "subject_length 9\n"
    << "subject_weight_units 1\n"
    << "subject_weight 25\n";
  if(genus.isEmpty() == false)
    h << "subject_genus " << genus << "\n";
  h << "end_of_header\n";
  for(int f=0; f < 2; f++) {
    h << "frame " << f << "\n"
      << "event_type 1\n"
      << "data_file_pointer 0 " << f * 48 << "\n"
      << "frame_start " << f * 60 << "\n"
      << "frame_duration 60\n"
      << "scale_factor 1\n"
      << "deadtime_correction 1.05\n"
      << "decay_correction " << 1.2 + 0.1 * f << "\n"
      << "end_of_header\n";
  }
  header.close();

  QFile data(path);
  return data.open(QIODevice::WriteOnly) && data.write(QByteArray(96, 0)) == 96;
}

void TestMedIOAttributes::concordeAttributes()
{
  const QString path = m_tmp.filePath("mpet.img");
  QVERIFY(writeConcordeHeader(path, 1));   // dose in mCi

  CConcordeImage file(path);
  QVERIFY(file.open(QIODevice::ReadOnly));
  CConcordeMainHeader* mh = NULL;
  QVERIFY(file.readMainHeader(mh));
  QScopedPointer<CConcordeMainHeader> mhGuard(mh);

  QJsonObject expected;
  expected["PatientID"] = QString("mouse-7");
  expected["PatientSize"] = 0.09;                 // 9 cm
  expected["PatientWeight"] = 0.025;              // 25 g
  expected["PatientPosition"] = QString("HFS");
  expected["StudyID"] = QString("S-1");
  expected["StudyDescription"] = QString("Study of the test images");
  expected["InstitutionName"] = QString("Test Institute");
  expected["OperatorsName"] = QJsonArray{QString("Operator Name")};
  expected["ManufacturerModelName"] = QString("2000");
  expected["AcquisitionDateTime"] = QString("2026-06-03T19:04:56");                 // local time, no time zone
  expected["RadiopharmaceuticalStartDateTime"] = QString("2026-06-03T17:40:00");
  expected["Radiopharmaceutical"] = QString("FDG");
  expected["RadionuclideTotalDose"] = 7.4e7;      // 2 mCi
  expected["RadionuclideHalfLife"] = 6586.2;
  expected["RadionuclidePositronFraction"] = 0.9673;
  expected["EnergyWindowLowerLimit"] = 350.0;
  expected["EnergyWindowUpperLimit"] = 650.0;
  expected["Units"] = QString("BQML");

  const QJsonObject main = mh->attributes();
  COMPARE_ATTRIBUTES(main, expected);
  const QJsonObject native = main["microPET"].toObject();
  QCOMPARE(native["dose"].toDouble(), 2.0);
  QCOMPARE(native["subject_weight"].toDouble(), 25.0);
  QCOMPARE(native["isotope"].toString(), QString("F-18"));
  QVERIFY(native.contains("calibration_factor") == false);
  QVERIFY(native.contains("x_dimension") == false);

  for(int f=1; f <= 2; f++) {
    CConcordeFrameHeader* fh = NULL;
    QVERIFY(file.readSubHeader(fh, f));
    QScopedPointer<CConcordeFrameHeader> fhGuard(fh);
    const QJsonObject frame = fh->attributes();
    QJsonObject expectedFrame;
    expectedFrame["ActualFrameDuration"] = 60000.0;
    expectedFrame["DecayFactor"] = 1.2 + 0.1 * (f - 1);
    expectedFrame["DeadTimeFactor"] = 1.05;
    COMPARE_ATTRIBUTES(frame, expectedFrame);
    QVERIFY(frame["microPET"].toObject().contains("scale_factor") == false);
  }
  file.close();

  // dose with unknown units: only in the native section
  const QString unknown = m_tmp.filePath("mpet-units.img");
  QVERIFY(writeConcordeHeader(unknown, 0));
  CConcordeImage file2(unknown);
  QVERIFY(file2.open(QIODevice::ReadOnly));
  CConcordeMainHeader* mh2 = NULL;
  QVERIFY(file2.readMainHeader(mh2));
  QScopedPointer<CConcordeMainHeader> mh2Guard(mh2);
  QVERIFY(mh2->attribute("RadionuclideTotalDose").isUndefined());
  QCOMPARE(mh2->attributes()["microPET"].toObject()["dose"].toDouble(), 2.0);

  // set in DICOM units: converted into the units of the header
  QVERIFY(mh2->setAttribute("RadionuclideTotalDose", 3.7e7));
  QCOMPARE(mh2->doseUnits(), CConcordeMainHeader::MBq);
  QCOMPARE(mh2->dose(), 37.0f);
  QVERIFY(mh2->setAttribute("PatientWeight", 0.03));
  QCOMPARE(mh2->subjectWeight(), 30.0f);   // g, the units of the header
}

//---------------------------------------------------------------------------------------------
// NIfTI: JSON written by earlier versions of CNIFTIConverter (ECAT7 main header
// fields at the top level; fixture written with nibabel)

// JSON header extension of a NIfTI file as stored
static QJsonObject niftiExtension(const QString& path)
{
  CNIFTIFile file(path);
  CNIFTIMainHeader* h = NULL;
  QJsonObject json;
  if(file.open(QIODevice::ReadOnly) && file.readMainHeader(h)) {
    json = (h->mainHeaderType() == CNIFTIMainHeader::NIFTI1MainHeader) ? static_cast<CNIFTI1MainHeader*>(h)->readHeaderExtension(file)
                                                                      : static_cast<CNIFTI2MainHeader*>(h)->readHeaderExtension(file);
  }
  delete h;
  return json;
}

void TestMedIOAttributes::niftiEarlierAttributes()
{
  CNIFTIFile file(QString(NIFTI_TEST_DATA_DIR) + "/n1_le_int16_ext.nii");
  QVERIFY(file.open(QIODevice::ReadOnly));
  CNIFTIMainHeader* h = NULL;
  QVERIFY(file.readMainHeader(h));
  QScopedPointer<CNIFTIMainHeader> hGuard(h);

  // {"Isotope_Name": "F-18", "Dosage": 300.5, "Frame_Duration": 600}
  const QJsonObject json = h->attributes();
  QCOMPARE(json["ECAT7"].toObject(), QJsonObject({{"Isotope_Name", "F-18"}, {"Dosage", 300.5}}));
  QCOMPARE(json["RadionuclideTotalDose"].toDouble(), 300.5);
  QCOMPARE(json["Frame_Duration"].toInt(), 600);
  QVERIFY(json.contains("NIfTI"));

  // no attributes of ECAT7 defaults (e.g. the energy window of a new ECAT7 header);
  // the isotope name gives the radionuclide code
  QStringList keys;
  foreach(const CMedIOHeaderDictionary::Entry* k, CMedIOHeaderDictionary::entries()) {
    if(json.contains(QString::fromLatin1(k->keyword)))
      keys.append(QString::fromLatin1(k->keyword));
  }
  QCOMPARE(keys, QStringList() << "RadionuclideTotalDose" << "RadionuclideCodeSequence");
  QCOMPARE(json["RadionuclideCodeSequence"].toObject(), (QJsonObject{{"CodeMeaning", "^18^Fluorine"}}));
}

//---------------------------------------------------------------------------------------------
// NIfTI: attributes written as JSON header extension and read back

void TestMedIOAttributes::niftiWrite_data()
{
  QTest::addColumn<QString>("name");
  QTest::addColumn<int>("version");

  QTest::newRow("NIfTI-1")      << "meta1.nii" << 1;
  QTest::newRow("NIfTI-2")      << "meta2.nii" << 2;
  QTest::newRow("compressed")   << "meta3.nii.gz" << 1;
  QTest::newRow("pair")         << "meta4.hdr" << 1;
}

void TestMedIOAttributes::niftiWrite()
{
  QFETCH(QString, name);
  QFETCH(int, version);

  const QString path = m_tmp.filePath(name);
  QByteArray data(4 * 3 * 2 * 2, 0);
  for(int i=0; i < data.size() / 2; i++)
    reinterpret_cast<qint16*>(data.data())[i] = static_cast<qint16>(i * 7 - 50);

  QJsonObject attributes;
  attributes["PatientName"] = QString("Doe^Jane");
  attributes["PatientWeight"] = 71.5;
  attributes["AcquisitionDateTime"] = QString("2026-06-03T17:04:56Z");
  attributes["Radiopharmaceutical"] = QString("FDG");
  attributes["RadionuclideTotalDose"] = 2.505e8;
  attributes["DecayCorrection"] = QString("START");
  attributes["CorrectedImage"] = QJsonArray{QString("ATTN"), QString("DECY")};
  attributes["RadionuclideCodeSequence"] = QJsonObject{{"CodeValue", "C-111A1"}, {"CodeMeaning", "^18^Fluorine"}};
  attributes["(0029,1010)"] = QString("private");
  attributes["ECAT7"] = QJsonObject{{"Patient_Dexterity", "R"}, {"Bin_Size", 0.225}};
  attributes["Frames"] = QJsonArray{QJsonObject{{"DecayFactor", 1.00158}, {"ECAT7", QJsonObject{{"Annotation", "f1"}}}}};

  {
    CNIFTIFile file(path, version == 2 ? CNIFTIMainHeader::NIFTI2 : CNIFTIMainHeader::NIFTI1);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QScopedPointer<CNIFTIMainHeader> header(file.createEmptyHeader());
    if(version == 2) {
      CNIFTI2MainHeader* h = static_cast<CNIFTI2MainHeader*>(header.data());
      h->setDim(0, 3); h->setDim(1, 4); h->setDim(2, 3); h->setDim(3, 2);
      h->setDataType(4); h->setBit_Pix(16);
      h->setDescrip("attributes test");
    } else {
      CNIFTI1MainHeader* h = static_cast<CNIFTI1MainHeader*>(header.data());
      h->setDim(0, 3); h->setDim(1, 4); h->setDim(2, 3); h->setDim(3, 2);
      h->setDataType(4); h->setBit_Pix(16);
      h->setDescrip("attributes test");
    }
    QVERIFY(header->updateAttributes(attributes));
    QVERIFY(file.writeMainHeader(*header));
    QVERIFY(file.writeMatrix(data));
    file.close();
  }

  // the attributes and the BIDS keys derived from them in the header extension
  const QJsonObject extension = niftiExtension(path);
  QCOMPARE(extension["PatientWeight"].toDouble(), 71.5);
  QCOMPARE(extension["TracerName"].toString(), QString("FDG"));
  QCOMPARE(extension["InjectedRadioactivity"].toDouble(), 250.5);
  QCOMPARE(extension["InjectedRadioactivityUnits"].toString(), QString("MBq"));
  QCOMPARE(extension["ImageDecayCorrected"].toBool(), true);
  QCOMPARE(extension["DecayCorrectionFactor"].toArray(), QJsonArray{1.00158});
  QVERIFY(extension.contains("NIfTI") == false);

  // read back: the attributes as written, the voxel data unchanged
  CNIFTIFile file(path);
  QVERIFY(file.open(QIODevice::ReadOnly));
  CNIFTIMainHeader* h = NULL;
  QVERIFY(file.readMainHeader(h));
  QScopedPointer<CNIFTIMainHeader> hGuard(h);
  QJsonObject json = h->attributes();
  QCOMPARE(json["NIfTI"].toObject()["descrip"].toString(), QString("attributes test"));
  json.remove("NIfTI");
  QCOMPARE(json, attributes);

  QByteArray* read = NULL;
  QVERIFY(file.readMatrix(read));
  QVERIFY(read->left(data.size()) == data);
  delete read;
}

//---------------------------------------------------------------------------------------------
// NIfTI: BIDS keys of other tools (JSON sidecar file)

void TestMedIOAttributes::niftiBids()
{
  const QString path = m_tmp.filePath("bids.nii");
  {
    CNIFTIFile file(path, CNIFTIMainHeader::NIFTI1);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QScopedPointer<CNIFTIMainHeader> header(file.createEmptyHeader());
    CNIFTI1MainHeader* h = static_cast<CNIFTI1MainHeader*>(header.data());
    h->setDim(0, 3); h->setDim(1, 2); h->setDim(2, 2); h->setDim(3, 2);
    h->setDataType(4); h->setBit_Pix(16);
    QVERIFY(file.writeMainHeader(*header));
    QVERIFY(file.writeMatrix(QByteArray(16, 0)));
    file.close();
  }

  QFile sidecar(m_tmp.filePath("bids.json"));
  QVERIFY(sidecar.open(QIODevice::WriteOnly));
  sidecar.write("{\"TracerName\": \"FDG\", \"InjectedRadioactivity\": 370, \"InjectedRadioactivityUnits\": \"MBq\","
                " \"ManufacturersModelName\": \"Biograph\", \"Units\": \"Bq/mL\", \"DecayCorrectionFactor\": [1.01, 1.02],"
                " \"FrameTimesStart\": [0, 60], \"FrameDuration\": [60, 60], \"PatientWeight\": 70}");
  sidecar.close();

  CNIFTIFile file(path);
  QVERIFY(file.open(QIODevice::ReadOnly));
  CNIFTIMainHeader* h = NULL;
  QVERIFY(file.readMainHeader(h));
  QScopedPointer<CNIFTIMainHeader> hGuard(h);
  const QJsonObject json = h->attributes();

  QCOMPARE(json["Radiopharmaceutical"].toString(), QString("FDG"));
  QCOMPARE(json["RadionuclideTotalDose"].toDouble(), 3.7e8);
  QCOMPARE(json["ManufacturerModelName"].toString(), QString("Biograph"));
  QCOMPARE(json["Units"].toString(), QString("BQML"));
  QCOMPARE(json["PatientWeight"].toDouble(), 70.0);
  QCOMPARE(json["Frames"].toArray().size(), 2);
  QCOMPARE(json["Frames"].toArray()[1].toObject()["DecayFactor"].toDouble(), 1.02);
  // the frame timing of NIfTI files is kept, the derived BIDS keys are not
  QVERIFY(json.contains("FrameTimesStart") && json.contains("FrameDuration"));
  QVERIFY(json.contains("TracerName") == false && json.contains("InjectedRadioactivity") == false);
}

//---------------------------------------------------------------------------------------------
// conversions between the formats (CMedIOData::readMainHeader(header, format),
// readMatrix(..., format), writeMatrix()): the attributes are carried along,
// not limited to what ECAT7 can store

void TestMedIOAttributes::conversionPhilipsNifti()
{
  const QString source = medioTestDataDir() + "/philips/pet-dynamic.img";
  CPhilipsFile philips(source);
  QVERIFY(philips.open(QIODevice::ReadOnly));
  CPhilipsMainHeader* philipsMain = NULL;
  QVERIFY(philips.readMainHeader(philipsMain));
  QScopedPointer<CPhilipsMainHeader> philipsMainGuard(philipsMain);
  const QJsonObject original = philipsMain->attributes();
  const QList<short> frames = philips.frameNumbers();

  // Philips -> NIfTI file
  const QString path = m_tmp.filePath("philips.nii");
  {
    CMedIOHeader* mh = NULL;
    QVERIFY(philips.readMainHeader(mh, CMedIOData::NIFTI));
    QScopedPointer<CMedIOHeader> mhGuard(mh);
    COMPARE_ATTRIBUTES(mh->attributes(), original);
    QCOMPARE(mh->attributes()["Philips"].toObject(), original["Philips"].toObject());
    QCOMPARE(mh->attributes()["Frames"].toArray().size(), frames.size());

    CNIFTIFile out(path, CNIFTIMainHeader::NIFTI1);
    QVERIFY(out.open(QIODevice::WriteOnly));
    mh->setMedIOData(&out);
    QVERIFY(out.writeMainHeader(*static_cast<CNIFTIMainHeader*>(mh)));
    for(int k=0; k < frames.size(); k++) {
      QByteArray* data = NULL;
      CMedIOHeader* sh = NULL;
      QVERIFY(philips.readMatrix(data, sh, frames[k]));
      QVERIFY(out.writeMatrix(*data, *sh, k + 1, philipsMain));
      delete data;
      delete sh;
    }
    out.close();
  }

  // NIfTI file -> Philips: the native Philips fields come back unchanged
  CNIFTIFile nifti(path);
  QVERIFY(nifti.open(QIODevice::ReadOnly));
  CMedIOHeader* niftiMain = NULL;
  QVERIFY(nifti.readMainHeader(niftiMain));
  QScopedPointer<CMedIOHeader> niftiMainGuard(niftiMain);
  COMPARE_ATTRIBUTES(niftiMain->attributes(), original);
  QCOMPARE(niftiMain->attributes()["Frames"].toArray().size(), frames.size());

  CMedIOHeader* back = NULL;
  QVERIFY(nifti.readMainHeader(back, CMedIOData::Philips));
  QScopedPointer<CMedIOHeader> backGuard(back);
  COMPARE_ATTRIBUTES(back->attributes(), original);
  QCOMPARE(back->attributes()["Philips"].toObject(), original["Philips"].toObject());

  // frames: the Philips sub header of the first slice
  for(int k=0; k < frames.size(); k++) {
    CPhilipsSubHeader* first = NULL;
    QVERIFY(philips.readSubHeader(first, frames[k], -1));
    QScopedPointer<CPhilipsSubHeader> firstGuard(first);

    QByteArray* data = NULL;
    CMedIOHeader* sh = NULL;
    QVERIFY(nifti.readMatrix(data, sh, CMedIOData::Philips, k + 1));
    QScopedPointer<QByteArray> dataGuard(data);
    QScopedPointer<CMedIOHeader> shGuard(sh);
    QCOMPARE(sh->attributes()["Philips"].toObject(), first->attributes()["Philips"].toObject());
  }
}

void TestMedIOAttributes::conversionConcordeEcat()
{
  // the microPET header holds local time (Central European Summer Time, UTC+2)
  MedIOTestTimeZone timeZone("Europe/Berlin");
  const QString path = m_tmp.filePath("mpet-ecat.img");
  QVERIFY(writeConcordeHeader(path, 2));   // dose in MBq

  CConcordeImage file(path);
  QVERIFY(file.open(QIODevice::ReadOnly));
  CMedIOHeader* mh = NULL;
  QVERIFY(file.readMainHeader(mh, CMedIOData::ECAT));
  QScopedPointer<CMedIOHeader> mhGuard(mh);
  QCOMPARE(mh->headerFormat(), CMedIOHeader::ECATMainHeader);
  const CECAT7MainHeader* ecat = static_cast<const CECAT7MainHeader*>(mh);

  // the attributes in the ECAT7 fields, in ECAT7 units
  QCOMPARE(QString(ecat->patient_ID()), QString("mouse-7"));
  QCOMPARE(ecat->patient_Weight(), 0.025f);
  QCOMPARE(ecat->patient_Height(), 9.0f);            // cm
  QCOMPARE(ecat->dosage(), 2.0e6f);                  // 2 MBq in Bq
  QCOMPARE(ecat->patient_Orientation(), CECAT7MainHeader::HF_Supine);
  QCOMPARE(QString(ecat->radiopharmaceutical()), QString("FDG"));
  // local time of the microPET header without time zone (19:04:56 CEST), stored as UTC
  QCOMPARE(mh->attribute("AcquisitionDateTime").toString(), QString("2026-06-03T17:04:56Z"));

  // the fields ECAT7 cannot store are kept: the microPET section
  const QJsonObject json = mh->attributes();
  QCOMPARE(json["microPET"].toObject()["subject_weight"].toDouble(), 25.0);
  QCOMPARE(json["microPET"].toObject()["isotope"].toString(), QString("F-18"));

  // frames
  QByteArray* data = NULL;
  CMedIOHeader* sh = NULL;
  QVERIFY(file.readMatrix(data, sh, CMedIOData::ECAT, 2));
  QScopedPointer<QByteArray> dataGuard(data);
  QScopedPointer<CMedIOHeader> shGuard(sh);
  QCOMPARE(sh->attribute("DecayFactor").toDouble(), 1.3);
  QCOMPARE(static_cast<const CECAT7SubHeaderImage*>(sh)->decay_Corr_Fctr(), 1.3f);
  QCOMPARE(sh->attribute("DeadTimeFactor").toDouble(), 1.05);   // no ECAT7 field: kept in the object
}

// a microPET header has no sex: the genus of the subject is its species. The study
// identifier is the study type of the ECAT7 header, next to the study description.
void TestMedIOAttributes::conversionConcordeSubject()
{
  foreach(const QByteArray& genus, QList<QByteArray>() << "" << "Mouse" << "Monkey" << "male" << "Felis" << "Rat") {
    const QString path = m_tmp.filePath("mpet-subject.img");
    QVERIFY(writeConcordeHeader(path, 2, genus));
    CConcordeImage file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    CMedIOHeader* mh = NULL;
    QVERIFY(file.readMainHeader(mh, CMedIOData::ECAT));
    QScopedPointer<CMedIOHeader> mhGuard(mh);
    const CECAT7MainHeader* ecat = static_cast<const CECAT7MainHeader*>(mh);
    QCOMPARE(ecat->patient_Sex(), CECAT7MainHeader::Sex_Unknown);
    QVERIFY(mh->attributes().contains("PatientSex") == false);
    QCOMPARE(QString(ecat->study_Type()), QString("S-1"));
    QCOMPARE(QString(ecat->study_Description()), QString("Study of the test images"));
    QCOMPARE(mh->attribute("StudyID").toString(), QString("S-1"));
    QCOMPARE(mh->attributes()["microPET"].toObject()["subject_genus"].toString(), QString::fromLatin1(genus));
  }
}

// updateAttributes(): the section of the native fields of the format of the header is
// changed field by field, all other sections are replaced as a whole
void TestMedIOAttributes::updateSections()
{
  const QJsonObject dicom{{"Modality", "PT"}, {"StudyTime", "120000"}, {"SeriesNumber", 4}};

  CECAT7MainHeader ecat(NULL, CECATMainHeader::ECAT7_Volume16);
  CDicomMainHeader series;
  foreach(CMedIOHeader* header, QList<CMedIOHeader*>() << &ecat << &series) {
    QVERIFY(header->updateAttributes(QJsonObject{{"PatientID", "P-1"}, {"DICOM", dicom}}));
    QCOMPARE(header->attribute("DICOM").toObject(), dicom);

    // one element given back with the whole section
    QJsonObject section = header->attribute("DICOM").toObject();
    section["Modality"] = "CT";
    QVERIFY(header->setAttribute("DICOM", section));
    QCOMPARE(header->attribute("DICOM").toObject(),
             (QJsonObject{{"Modality", "CT"}, {"StudyTime", "120000"}, {"SeriesNumber", 4}}));

    // the element alone replaces the section, the other keys are kept
    QVERIFY(header->updateAttributes(QJsonObject{{"DICOM", QJsonObject{{"Modality", "MR"}}}}));
    QCOMPARE(header->attribute("DICOM").toObject(), (QJsonObject{{"Modality", "MR"}}));
    QCOMPARE(header->attribute("PatientID").toString(), QString("P-1"));

    // null removes it
    QVERIFY(header->setAttribute("DICOM", QJsonValue(QJsonValue::Null)));
    QVERIFY(header->attributes().contains("DICOM") == false);
  }

  // the native fields of the format of the header
  QVERIFY(ecat.updateAttributes(QJsonObject{{"ECAT7", QJsonObject{{"Study_Type", "study"}, {"Operator_Name", "operator"}}}}));
  QVERIFY(ecat.updateAttributes(QJsonObject{{"ECAT7", QJsonObject{{"Study_Type", "other"}}}}));
  QCOMPARE(QString(ecat.study_Type()), QString("other"));
  QCOMPARE(QString(ecat.operator_Name()), QString("operator"));
}

void TestMedIOAttributes::conversionEcatFrames()
{
  const QString file = "ecat/pet-dynamic.v";
  const QJsonArray expectedFrames = expectedValues(file)["attributes"].toObject()["frames"].toArray();

  CECATFile ecat(medioTestDataDir() + "/" + file);
  QVERIFY(ecat.open(QIODevice::ReadOnly));
  const QList<short> frames = ecat.frameNumbers();

  // NIfTI main header: the frame attributes of all frames
  CMedIOHeader* mh = NULL;
  QVERIFY(ecat.readMainHeader(mh, CMedIOData::NIFTI));
  QScopedPointer<CMedIOHeader> mhGuard(mh);
  const QJsonArray niftiFrames = mh->attribute("Frames").toArray();
  QCOMPARE(niftiFrames.size(), frames.size());

  for(int k=0; k < frames.size(); k++) {
    COMPARE_ATTRIBUTES(niftiFrames[k].toObject(), expectedFrames[k].toObject());
    QVERIFY(niftiFrames[k].toObject()["ECAT7"].toObject().contains("Annotation"));

    // Philips sub header: the decay factor (no Philips field) kept in the object
    QByteArray* data = NULL;
    CMedIOHeader* sh = NULL;
    QVERIFY(ecat.readMatrix(data, sh, CMedIOData::Philips, frames[k]));
    QScopedPointer<QByteArray> dataGuard(data);
    QScopedPointer<CMedIOHeader> shGuard(sh);
    COMPARE_ATTRIBUTES(sh->attributes(), expectedFrames[k].toObject(), QStringList() << "DecayFactor");
    QVERIFY(sh->attributes()["ECAT7"].toObject().contains("Annotation"));

    // NIfTI representation of the frame: main attributes and the frame in "Frames"
    QByteArray* niftiData = NULL;
    CMedIOHeader* niftiHeader = NULL;
    QVERIFY(ecat.readMatrix(niftiData, niftiHeader, CMedIOData::NIFTI, frames[k]));
    QScopedPointer<QByteArray> niftiDataGuard(niftiData);
    QScopedPointer<CMedIOHeader> niftiHeaderGuard(niftiHeader);
    QCOMPARE(niftiHeader->attribute("Frames").toArray().size(), 1);
    COMPARE_ATTRIBUTES(niftiHeader->attribute("Frames").toArray()[0].toObject(), expectedFrames[k].toObject());
    QCOMPARE(niftiHeader->attribute("PatientWeight").toDouble(), 8.63);
  }
}

QTEST_GUILESS_MAIN(TestMedIOAttributes)
#include "testMedIOAttributes.moc"
