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

// Tests of CMedIOVolume: values, scaling and reorientation. The expected
// voxel of every reoriented voxel is computed in the test from the original
// affine (inverse transformation of the voxel position).

#include <CMedIOVolume.h>

#include <QtTest/QtTest>

#include <QJsonObject>

#include <cmath>
#include <cstring>
#include <limits>

// 4 x 3 x 2 int16 volume with stored value = 1 + linear index
static CMedIOVolume makeVolume(const double m[3][4])
{
  QByteArray data(24 * 2, '\0');
  for(int i=0; i < 24; i++)
    reinterpret_cast<qint16*>(data.data())[i] = static_cast<qint16>(i + 1);

  CMedIOVolume v;
  v.setData(4, 3, 2, CMedIOVolume::Int16, data);
  v.setAffine(m);
  return v;
}

// voxel (possibly fractional) of the original volume at LPS position p
static void inverse(const double a[3][4], const double p[3], double v[3])
{
  const double q[3] = { p[0] - a[0][3], p[1] - a[1][3], p[2] - a[2][3] };
  const double det = a[0][0]*(a[1][1]*a[2][2]-a[1][2]*a[2][1]) - a[0][1]*(a[1][0]*a[2][2]-a[1][2]*a[2][0]) + a[0][2]*(a[1][0]*a[2][1]-a[1][1]*a[2][0]);
  for(int i=0; i < 3; i++) {
    v[i] = 0.0;
    for(int j=0; j < 3; j++) {
      const int i1 = (j + 1) % 3, i2 = (j + 2) % 3, j1 = (i + 1) % 3, j2 = (i + 2) % 3;
      v[i] += (a[i1][j1] * a[i2][j2] - a[i1][j2] * a[i2][j1]) / det * q[j];
    }
  }
}

class TestMedIOVolume : public QObject
{
  Q_OBJECT

  private slots:
    void values();
    void reorient_data();
    void reorient();
    void planeScales();
    void errors();
    void largeVolume();
    void sameGeometry();
    void obliqueAxes();
    void obliqueDeviation();
    void resample();
    void resampleScaledValues();
    void resampleUnchanged();
};

void TestMedIOVolume::values()
{
  const double m[3][4] = { { 2, 0, 0, 10 }, { 0, 2.5, 0, -20 }, { 0, 0, 3, -30 } };
  CMedIOVolume v = makeVolume(m);

  QCOMPARE(v.voxelCount(), static_cast<qint64>(24));
  QCOMPARE(v.dimension(0), 4); QCOMPARE(v.dimension(1), 3); QCOMPARE(v.dimension(2), 2);
  QCOMPARE(v.voxelSize(1), 2.5);
  QCOMPARE(v.orientation(), QString("LPS"));

  v.setScaleFactor(0.5);
  v.setScaleFactor(1, 2.0);
  v.setIntercept(1.0);
  QVERIFY(v.hasUniformScaleFactor() == false);
  QCOMPARE(v.storedValue(13), 14.0);
  QCOMPARE(v.value(0), 1.5);        // plane 0: 1 x 0.5 + 1
  QCOMPARE(v.value(13), 29.0);      // plane 1: 14 x 2 + 1

  CMedIOVolume copy(v);
  copy.convertToPhysicalValues();
  QCOMPARE(copy.dataType(), CMedIOVolume::Float32);
  QCOMPARE(copy.scaleFactor(1), 1.0);
  QCOMPARE(copy.intercept(), 0.0);
  for(qint64 i=0; i < 24; i++)
    QCOMPARE(copy.value(i), v.value(i));
  QCOMPARE(v.dataType(), CMedIOVolume::Int16); // copies are independent

  double p[3];
  v.position(1, 2, 1, p);
  QCOMPARE(p[0], 12.0); QCOMPARE(p[1], -15.0); QCOMPARE(p[2], -27.0);
}

void TestMedIOVolume::reorient_data()
{
  QTest::addColumn<QVector<double> >("affine");
  QTest::addColumn<QString>("source");   // orientation code of the affine
  QTest::addColumn<QString>("target");
  QTest::addColumn<bool>("oblique");

  const QVector<double> lps = QVector<double>() << 2 << 0 << 0 << 10 << 0 << 2.5 << 0 << -20 << 0 << 0 << 3 << -30;
  const QVector<double> ras = QVector<double>() << -2 << 0 << 0 << 10 << 0 << -2.5 << 0 << -20 << 0 << 0 << 3 << -30;
  const QVector<double> permuted = QVector<double>() << 0 << 0 << -3 << 10 << 2 << 0 << 0 << -20 << 0 << 2.5 << 0 << -30;
  const QVector<double> oblique = QVector<double>() << 1.98 << 0.2 << 0 << 10 << -0.2 << 2.48 << 0 << -20 << 0 << 0 << 3 << -30;

  QTest::newRow("LPS -> LPI (ECAT7)")  << lps << "LPS" << "LPI" << false;
  QTest::newRow("LPS -> RAS")          << lps << "LPS" << "RAS" << false;
  QTest::newRow("RAS -> LPI")          << ras << "RAS" << "LPI" << false;
  QTest::newRow("RAS -> RAS")          << ras << "RAS" << "RAS" << false;
  QTest::newRow("PSR -> LPI")          << permuted << "PSR" << "LPI" << false;
  QTest::newRow("PSR -> SRA")          << permuted << "PSR" << "SRA" << false;
  QTest::newRow("oblique -> LPI")      << oblique << "LPS" << "LPI" << true;
  QTest::newRow("lower case")          << lps << "LPS" << "rai" << false;
}

void TestMedIOVolume::reorient()
{
  QFETCH(QVector<double>, affine);
  QFETCH(QString, source);
  QFETCH(QString, target);
  QFETCH(bool, oblique);

  double a[3][4];
  for(int i=0; i < 12; i++)
    a[i / 4][i % 4] = affine[i];

  CMedIOVolume v = makeVolume(a);
  v.setFrameStart(10.0);
  QCOMPARE(v.orientation(), source);

  bool isOblique = !oblique;
  QVERIFY(v.reorient(target, &isOblique));
  QCOMPARE(isOblique, oblique);
  QCOMPARE(v.orientation(), target.toUpper());
  QCOMPARE(v.voxelCount(), static_cast<qint64>(24));
  QCOMPARE(v.frameStart(), 10.0);

  // every voxel keeps its position: value = 1 + index of the original voxel at that position
  for(int k=0; k < v.dimension(2); k++)
    for(int j=0; j < v.dimension(1); j++)
      for(int i=0; i < v.dimension(0); i++) {
        double p[3], o[3];
        v.position(i, j, k, p);
        inverse(a, p, o);
        for(int r=0; r < 3; r++)
          QVERIFY2(std::fabs(o[r] - qRound(o[r])) < 1e-6, qPrintable(QString("voxel (%1,%2,%3)").arg(i).arg(j).arg(k)));
        const qint64 index = i + v.dimension(0) * (j + static_cast<qint64>(v.dimension(1)) * k);
        QCOMPARE(v.value(index), 1.0 + qRound(o[0]) + 4 * (qRound(o[1]) + 3 * qRound(o[2])));
      }

  // a volume without data changes its geometry only
  CMedIOVolume empty;
  empty.setAffine(a);
  QVERIFY(empty.reorient(target));
  QCOMPARE(empty.orientation(), target.toUpper());
}

void TestMedIOVolume::planeScales()
{
  // reversed planes keep their scale factors
  const double lps[3][4] = { { 2, 0, 0, 0 }, { 0, 2, 0, 0 }, { 0, 0, 3, 0 } };
  CMedIOVolume v = makeVolume(lps);
  v.setScaleFactor(0, 0.5);
  v.setScaleFactor(1, 2.0);
  QVERIFY(v.reorient("LPI"));
  QCOMPARE(v.dataType(), CMedIOVolume::Int16);
  QCOMPARE(v.scaleFactor(0), 2.0);
  QCOMPARE(v.scaleFactor(1), 0.5);
  QCOMPARE(v.value(0), 13 * 2.0);

  // planes becoming rows: physical values
  CMedIOVolume w = makeVolume(lps);
  w.setScaleFactor(0, 0.5);
  w.setScaleFactor(1, 2.0);
  QVERIFY(w.reorient("SPL"));
  QCOMPARE(w.dataType(), CMedIOVolume::Float32);
  QVERIFY(w.hasUniformScaleFactor());
  QCOMPARE(w.dimension(0), 2);
  QCOMPARE(w.value(1), 13 * 2.0); // voxel (1, 0, 0) = original (0, 0, 1)
}

void TestMedIOVolume::errors()
{
  const double lps[3][4] = { { 2, 0, 0, 0 }, { 0, 2, 0, 0 }, { 0, 0, 3, 0 } };
  CMedIOVolume v = makeVolume(lps);
  QVERIFY(v.reorient("LP") == false);
  QVERIFY(v.reorient("LPX") == false);
  QVERIFY(v.reorient("LRS") == false);   // two letters for x
  QCOMPARE(v.orientation(), QString("LPS"));

  const double degenerate[3][4] = { { 2, 2, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 3, 0 } };
  CMedIOVolume d = makeVolume(degenerate);
  QVERIFY(d.reorient("LPI") == false);

  CMedIOVolume bad;
  QVERIFY(bad.setData(4, 3, 2, CMedIOVolume::Int16, QByteArray(10, '\0')) == false);
  QVERIFY(bad.setData(0, 3, 2, CMedIOVolume::Int16, QByteArray()) == false);
  QVERIFY(bad.setData(1, 1, 1, CMedIOVolume::UnknownDataType, QByteArray(1, '\0')) == false);
  QVERIFY(bad.isEmpty());
}

// physical values that do not fit into the voxel data of a volume (a
// QByteArray, < 2 GB): 1024 x 1024 x 513 uint8 voxels (538 MB) are 2.16 GB
// as float32. The conversion fails and leaves the volume unchanged.
void TestMedIOVolume::largeVolume()
{
  const int nx = 1024, ny = 1024, nz = 513;
  const qint64 voxels = static_cast<qint64>(nx) * ny * nz;
  QVERIFY(voxels * 4 > std::numeric_limits<int>::max());

  CMedIOVolume v;
  QVERIFY(v.setData(nx, ny, nz, CMedIOVolume::UInt8, QByteArray(static_cast<int>(voxels), '\1')));
  const double lps[3][4] = { { 2, 0, 0, 0 }, { 0, 2, 0, 0 }, { 0, 0, 3, 0 } };
  v.setAffine(lps);
  v.setScaleFactor(2.0);
  v.setScaleFactor(1, 4.0);

  QVERIFY(v.convertToPhysicalValues() == false);
  QCOMPARE(static_cast<int>(v.dataType()), static_cast<int>(CMedIOVolume::UInt8));
  QCOMPARE(static_cast<qint64>(v.data().size()), voxels);
  QCOMPARE(v.scaleFactor(1), 4.0);
  QCOMPARE(v.value(0), 2.0);

  // reorienting the planes needs the physical values (different scale factors)
  QVERIFY(v.reorient("SLP") == false);
  QCOMPARE(v.orientation(), QString("LPS"));
  QCOMPARE(static_cast<int>(v.dataType()), static_cast<int>(CMedIOVolume::UInt8));

  // the planes stay planes: no conversion needed
  QVERIFY(v.reorient("RPS"));
  QCOMPARE(v.orientation(), QString("RPS"));
  QCOMPARE(v.scaleFactor(1), 4.0);
}

// hasSameGeometry(): same dimensions and voxel positions within the precision of the formats
void TestMedIOVolume::sameGeometry()
{
  const double m[3][4] = { { 2, 0, 0, -100 }, { 0, 2.5, 0, 50 }, { 0, 0, 3, 1000 } };
  const CMedIOVolume a = makeVolume(m);
  QVERIFY(a.hasSameGeometry(a));
  QVERIFY(a.hasSameGeometry(makeVolume(m)));

  // other values and data types do not matter
  CMedIOVolume values = makeVolume(m);
  values.setScaleFactor(0.5);
  QVERIFY(values.convertToPhysicalValues());
  QVERIFY(a.hasSameGeometry(values));

  // differences within 1e-3 + 1e-6 x |element| (e.g. float32 positions) are the same geometry
  double n[3][4];
  memcpy(n, m, sizeof(n));
  n[2][3] = 1000 + 1e-3 + 0.9e-3;      // 1e-3 + 1e-6 x 1000 = 2e-3
  QVERIFY(a.hasSameGeometry(makeVolume(n)));
  QVERIFY(makeVolume(n).hasSameGeometry(a));
  n[2][3] = 1000.003;
  QVERIFY(a.hasSameGeometry(makeVolume(n)) == false);
  memcpy(n, m, sizeof(n));
  n[0][0] = 2.0015;
  QVERIFY(a.hasSameGeometry(makeVolume(n)) == false);

  // other dimensions
  QByteArray data(24 * 2, '\0');
  CMedIOVolume other;
  QVERIFY(other.setData(2, 3, 4, CMedIOVolume::Int16, data));
  other.setAffine(m);
  QVERIFY(a.hasSameGeometry(other) == false);
  QVERIFY(a.hasSameGeometry(CMedIOVolume()) == false);
}

void TestMedIOVolume::obliqueAxes()
{
  const double aligned[3][4] = { { 0, -2.5, 0, 10 }, { 2, 0, 0, -20 }, { 0, 0, -3, -30 } };
  const double rotated[3][4] = { { 4, -3, 0, 0 }, { 3, 4, 0, 0 }, { 0, 0, -2, 10 } };
  const double sheared[3][4] = { { 2, 0, 0, 0 }, { 0.5, 2.5, 0, 0 }, { 0, 0, 3, 0 } };
  QVERIFY(makeVolume(aligned).hasObliqueAxes() == false);
  QVERIFY(makeVolume(rotated).hasObliqueAxes());
  QVERIFY(makeVolume(sheared).hasObliqueAxes());
  QVERIFY(CMedIOVolume().hasObliqueAxes() == false);
}

// How far oblique axes are off the patient axes, and the closest axes without resampling.
//
// The volume of resample() below (4 x 3 x 2 voxels of 5 x 5 x 2 mm): its voxel axes are
// (4, 3, 0), (-3, 4, 0) and (0, 0, -2) mm, the closest patient axes (5, 0, 0), (0, 5, 0) and
// (0, 0, -2). A corner is (1.5, 1, 0.5) voxels from the center; the axes differ by
// (-1, 3, 0) and (-3, -1, 0), which moves it by up to 1.5 + 3 = 4.5 mm along x and
// 4.5 + 1 = 5.5 mm along y, i.e. 1.1 voxels. The center (voxel (1.5, 1, 0.5): position
// (3, 8.5, 9)) keeps its position on the closest axes: x = -4.5 + 5 i, y = 3.5 + 5 j,
// z = 10 - 2 k.
void TestMedIOVolume::obliqueDeviation()
{
  const double m[3][4] = { { 4, -3, 0, 0 }, { 3, 4, 0, 0 }, { 0, 0, -2, 10 } };
  CMedIOVolume v = makeVolume(m);
  QVERIFY(std::fabs(v.obliqueDeviation() - 1.1) < 1e-12);

  const CMedIOVolume before(v);
  QVERIFY(v.alignToPatientAxes());
  QVERIFY(v.hasObliqueAxes() == false);
  QCOMPARE(v.obliqueDeviation(), 0.0);
  QCOMPARE(v.orientation(), QString("LPI"));
  const double expected[3][4] = { { 5, 0, 0, -4.5 }, { 0, 5, 0, 3.5 }, { 0, 0, -2, 10 } };
  for(int i=0; i < 3; i++)
    for(int j=0; j < 4; j++)
      QVERIFY2(std::fabs(v.affine(i, j) - expected[i][j]) < 1e-12, qPrintable(QString("affine[%1][%2]").arg(i).arg(j)));
  // the voxel data is not touched
  QCOMPARE(v.dataType(), CMedIOVolume::Int16);
  QCOMPARE(v.data(), before.data());
  for(int a=0; a < 3; a++)
    QCOMPARE(v.dimension(a), before.dimension(a));

  // no deviation without oblique axes, whatever the order and direction of the axes
  const double aligned[3][4] = { { 0, -2.5, 0, 10 }, { 2, 0, 0, -20 }, { 0, 0, -3, -30 } };
  CMedIOVolume a = makeVolume(aligned);
  QCOMPARE(a.obliqueDeviation(), 0.0);
  QVERIFY(a.alignToPatientAxes());
  for(int i=0; i < 3; i++)
    for(int j=0; j < 4; j++)
      QCOMPARE(a.affine(i, j), aligned[i][j]);
  QCOMPARE(CMedIOVolume().obliqueDeviation(), 0.0);

  // a rotation by a small angle: the x axis (2, 0.02, 0), the y axis (-0.025, 2.5, 0) mm.
  // The corner (1.5, 1) voxels from the center moves by 0.025 mm along x (and 0.0001 x 1.5
  // from the length of the x axis, 2.0001 mm) and 0.02 x 1.5 mm along y: 0.0126 voxels
  const double small[3][4] = { { 2, -0.025, 0, 0 }, { 0.02, 2.5, 0, 0 }, { 0, 0, 3, 0 } };
  const CMedIOVolume slightly = makeVolume(small);
  QVERIFY(slightly.hasObliqueAxes());
  QVERIFY(std::fabs(slightly.obliqueDeviation() - 0.0126) < 1e-4);
}

// Resampling onto the patient axes, with values computed by hand.
//
// The 4 x 3 x 2 volume (voxel sizes 5 x 5 x 2 mm, orientation LPI) has the positions
//   x = 4 i - 3 j,  y = 3 i + 4 j,  z = 10 - 2 k
// The centers of its voxels lie in x = -6..12 (18 mm: 4 steps of 5 mm cover 20 mm),
// y = 0..17 (4 steps) and z = 8..10 (1 step), so the new grid has 5 x 5 x 2 voxels
// around the same center (3, 8.5, 9):
//   x = -7 + 5 a,  y = -1.5 + 5 b,  z = 10 - 2 c
// and voxel (a, b, c) lies at the old (fractional) voxel
//   i = (4 x + 3 y) / 25 = -1.3 + 0.8 a + 0.6 b,  j = (-3 x + 4 y) / 25 = 0.6 - 0.6 a + 0.8 b,  k = c
// which is inside the old voxels for -0.5 <= i <= 3.5 and -0.5 <= j <= 2.5.
void TestMedIOVolume::resample()
{
  const double m[3][4] = { { 4, -3, 0, 0 }, { 3, 4, 0, 0 }, { 0, 0, -2, 10 } };
  const double expectedAffine[3][4] = { { 5, 0, 0, -7 }, { 0, 5, 0, -1.5 }, { 0, 0, -2, 10 } };

  struct Voxel { int a, b; double linear, nearest; };
  // stored value 1 + i + 4 j + 12 k, a linear function the interpolation reproduces
  const Voxel voxels[] = {
    { 2, 1, 2.7, 2.0 },    // i = 0.9, j = 0.2: 1 + 0.9 + 0.8; closest voxel (1, 0)
    { 3, 2, 4.9, 3.0 },    // i = 2.3, j = 0.4: 1 + 2.3 + 1.6; closest voxel (2, 0)
    { 1, 2, 8.1, 10.0 },   // i = 0.7, j = 1.6: 1 + 0.7 + 6.4; closest voxel (1, 2)
    { 1, 3, 10.3, 10.0 },  // i = 1.3, j = 2.4: the outer half of row j = 2: 1 + 1.3 + 8; voxel (1, 2)
    { 0, 2, 9.0, 9.0 },    // i = -0.1, j = 2.2: in the outer halves of voxel (0, 2)
    { 0, 0, 0.0, 0.0 },    // i = -1.3: outside
    { 4, 4, 0.0, 0.0 },    // i = 4.3: outside
    { 4, 0, 0.0, 0.0 }     // j = -1.8: outside
  };

  for(int method = 0; method < 2; method++)
  {
    const CMedIOVolume::Interpolation interpolation = method ? CMedIOVolume::NearestNeighbor : CMedIOVolume::Trilinear;
    CMedIOVolume v = makeVolume(m);
    v.setFrameStart(10.0);
    v.setFrameDuration(20.0);
    v.setAttributes(QJsonObject{{"DecayFactor", 1.25}});
    QCOMPARE(v.orientation(), QString("LPI"));

    QVERIFY(v.resampleToPatientAxes(interpolation));
    QVERIFY(v.hasObliqueAxes() == false);
    QCOMPARE(v.orientation(), QString("LPI"));
    QCOMPARE(v.dimension(0), 5); QCOMPARE(v.dimension(1), 5); QCOMPARE(v.dimension(2), 2);
    for(int i=0; i < 3; i++)
      for(int j=0; j < 4; j++)
        QVERIFY2(std::fabs(v.affine(i, j) - expectedAffine[i][j]) < 1e-12, qPrintable(QString("affine[%1][%2]").arg(i).arg(j)));
    QCOMPARE(v.dataType(), CMedIOVolume::Float32);
    QCOMPARE(v.scaleFactor(), 1.0);
    QCOMPARE(v.intercept(), 0.0);
    QCOMPARE(v.frameStart(), 10.0);
    QCOMPARE(v.frameDuration(), 20.0);
    QCOMPARE(v.attributes().value("DecayFactor").toDouble(), 1.25);

    for(unsigned n=0; n < sizeof(voxels) / sizeof(voxels[0]); n++)
      for(int c=0; c < 2; c++) {
        double expected = method ? voxels[n].nearest : voxels[n].linear;
        if(expected != 0.0)
          expected += 12.0 * c;   // plane k = c
        const double value = v.value(voxels[n].a + 5 * (voxels[n].b + 5 * c));
        QVERIFY2(std::fabs(value - expected) < 1e-5,
                 qPrintable(QString("voxel (%1, %2, %3): %4 instead of %5").arg(voxels[n].a).arg(voxels[n].b).arg(c).arg(value).arg(expected)));
      }
  }

  // values that are no linear function, (1 + i + 4 j + 12 k)^2:
  //   voxel (2, 1, 0), i = 0.9, j = 0.2: 0.1 x 0.8 x 1 + 0.9 x 0.8 x 4 + 0.1 x 0.2 x 25 + 0.9 x 0.2 x 36 = 9.94
  //   voxel (2, 2, 0), i = 1.5, j = 1: (36 + 49) / 2 = 42.5
  QByteArray data(24 * int(sizeof(float)), '\0');
  for(int i=0; i < 24; i++)
    reinterpret_cast<float*>(data.data())[i] = float((i + 1) * (i + 1));
  CMedIOVolume squares;
  QVERIFY(squares.setData(4, 3, 2, CMedIOVolume::Float32, data));
  squares.setAffine(m);
  QVERIFY(squares.resampleToPatientAxes());
  QVERIFY(std::fabs(squares.value(2 + 5 * 1) - 9.94) < 1e-5);
  QVERIFY(std::fabs(squares.value(2 + 5 * 2) - 42.5) < 1e-5);

  // float64 data stays float64
  QByteArray doubles(24 * int(sizeof(double)), '\0');
  for(int i=0; i < 24; i++)
    reinterpret_cast<double*>(doubles.data())[i] = i + 1;
  CMedIOVolume d;
  QVERIFY(d.setData(4, 3, 2, CMedIOVolume::Float64, doubles));
  d.setAffine(m);
  QVERIFY(d.resampleToPatientAxes());
  QCOMPARE(d.dataType(), CMedIOVolume::Float64);
  QVERIFY(std::fabs(d.value(2 + 5 * 1) - 2.7) < 1e-12);
}

// the physical values are resampled: scale factors per plane and the intercept
void TestMedIOVolume::resampleScaledValues()
{
  const double m[3][4] = { { 4, -3, 0, 0 }, { 3, 4, 0, 0 }, { 0, 0, -2, 10 } };
  CMedIOVolume v = makeVolume(m);
  v.setScaleFactor(0, 0.5);
  v.setScaleFactor(1, 2.0);
  v.setIntercept(1.0);
  QVERIFY(v.resampleToPatientAxes());

  // voxel (2, 1, c) at i = 0.9, j = 0.2 (see resample()): stored value 2.7 + 12 c
  QVERIFY(std::fabs(v.value(2 + 5 * 1) - (2.7 * 0.5 + 1.0)) < 1e-5);
  QVERIFY(std::fabs(v.value(2 + 5 * (1 + 5)) - (14.7 * 2.0 + 1.0)) < 1e-5);
  // outside: 0, not the intercept
  QCOMPARE(v.value(0), 0.0);
  QCOMPARE(v.scaleFactor(1), 1.0);
  QCOMPARE(v.intercept(), 0.0);
}

// volumes without oblique axes are not changed, and empty volumes are an error
void TestMedIOVolume::resampleUnchanged()
{
  const double m[3][4] = { { 0, -2.5, 0, 10 }, { 2, 0, 0, -20 }, { 0, 0, -3, -30 } };
  CMedIOVolume v = makeVolume(m);
  v.setScaleFactor(0.5);
  const CMedIOVolume before(v);
  QVERIFY(v.resampleToPatientAxes());
  QVERIFY(v.resampleToPatientAxes(CMedIOVolume::NearestNeighbor));
  QCOMPARE(v.dataType(), CMedIOVolume::Int16);
  QCOMPARE(v.data(), before.data());
  QCOMPARE(v.scaleFactor(), 0.5);
  for(int i=0; i < 3; i++) {
    QCOMPARE(v.dimension(i), before.dimension(i));
    for(int j=0; j < 4; j++)
      QCOMPARE(v.affine(i, j), m[i][j]);
  }

  CMedIOVolume empty;
  QVERIFY(empty.resampleToPatientAxes() == false);
}

QTEST_GUILESS_MAIN(TestMedIOVolume)
#include "testMedIOVolume.moc"
