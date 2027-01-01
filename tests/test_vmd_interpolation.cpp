/*
  Copyright 2022-2023  Nagoya Institute of Technology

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

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "MMDFiles.h"

namespace {

double evalBezier(double t, double p1, double p2)
{
   return (1.0 + 3.0 * p1 - 3.0 * p2) * t * t * t + (3.0 * p2 - 6.0 * p1) * t * t + 3.0 * p1 * t;
}

double solveBezierXDouble(double x, double x1, double x2)
{
   if (x <= 0.0)
      return 0.0;
   if (x >= 1.0)
      return 1.0;

   double lo = 0.0;
   double hi = 1.0;
   for (int i = 0; i < 80; i++) {
      double mid = 0.5 * (lo + hi);
      if (evalBezier(mid, x1, x2) < x)
         lo = mid;
      else
         hi = mid;
   }
   return 0.5 * (lo + hi);
}

bool checkTable(const char *label, const float *table, int bx1, int by1, int bx2, int by2, float tol)
{
   if (table == NULL) {
      fprintf(stderr, "FAIL [%s]: interpolation table is NULL\n", label);
      return false;
   }

   if (table[0] != 0.0f || table[VMD_INTERPOLATIONTABLESIZE] != 1.0f) {
      fprintf(stderr, "FAIL [%s]: invalid endpoints (%.6f, %.6f)\n",
              label, table[0], table[VMD_INTERPOLATIONTABLESIZE]);
      return false;
   }

   double x1 = bx1 / 127.0;
   double y1 = by1 / 127.0;
   double x2 = bx2 / 127.0;
   double y2 = by2 / 127.0;

   double maxErr = 0.0;
   int worstIdx = -1;
   bool ok = true;

   for (int d = 0; d <= VMD_INTERPOLATIONTABLESIZE; d++) {
      double x = (double)d / (double)VMD_INTERPOLATIONTABLESIZE;
      double tRef = solveBezierXDouble(x, x1, x2);
      double yRef = evalBezier(tRef, y1, y2);
      double err = fabs((double)table[d] - yRef);
      if (err > maxErr) {
         maxErr = err;
         worstIdx = d;
      }
      if (d > 0 && table[d] < table[d - 1] - 1e-5f) {
         fprintf(stderr, "FAIL [%s]: non-monotonic table at d=%d (%.6f < %.6f)\n",
                 label, d, table[d], table[d - 1]);
         ok = false;
         break;
      }
   }

   if (maxErr > tol) {
      fprintf(stderr, "FAIL [%s]: max error %.6f at d=%d exceeds tol %.6f\n",
              label, maxErr, worstIdx, tol);
      ok = false;
   }
   return ok;
}

bool testBoneCurves()
{
   struct Case {
      const char *name;
      int x1, y1, x2, y2;
   };
   const Case cases[] = {
      {"cubic_t3", 0, 127, 0, 127},
      {"cubic_1mt3", 127, 0, 127, 0},
      {"inflection", 127, 0, 0, 127},
      {"scurve_0_1", 0, 127, 127, 0},
      {"near_inflect", 126, 0, 0, 127},
      {"near_end", 126, 0, 127, 0},
      {"linear", 20, 20, 107, 107},
   };
   const unsigned int numCases = (unsigned int)(sizeof(cases) / sizeof(cases[0]));

   std::vector<unsigned char> buf(
      sizeof(VMDFile_Header) + sizeof(unsigned int) + numCases * sizeof(VMDFile_BoneFrame) + sizeof(unsigned int), 0);
   unsigned char *p = buf.data();

   VMDFile_Header hdr;
   memset(&hdr, 0, sizeof(hdr));
   memcpy(hdr.header, "Vocaloid Motion Data 0002", 25);
   memcpy(p, &hdr, sizeof(hdr));
   p += sizeof(hdr);

   memcpy(p, &numCases, sizeof(numCases));
   p += sizeof(numCases);

   for (unsigned int i = 0; i < numCases; i++) {
      VMDFile_BoneFrame bf;
      memset(&bf, 0, sizeof(bf));
      strncpy(bf.name, cases[i].name, 14);
      bf.keyFrame = 10;
      bf.rot[3] = 1.0f;
      memset(bf.interpolation, 20, 64);
      for (int ch = 0; ch < 4; ch++) {
         int base = ch * 16;
         bf.interpolation[base] = (char)cases[i].x1;
         bf.interpolation[4 + base] = (char)cases[i].y1;
         bf.interpolation[8 + base] = (char)cases[i].x2;
         bf.interpolation[12 + base] = (char)cases[i].y2;
      }
      memcpy(p, &bf, sizeof(bf));
      p += sizeof(bf);
   }

   VMD vmd;
   if (!vmd.parse(buf.data(), (unsigned long)buf.size())) {
      fprintf(stderr, "FAIL: VMD::parse failed on synthetic bone VMD\n");
      return false;
   }

   bool ok = true;
   unsigned int checked = 0;
   for (BoneMotionLink *bl = vmd.getBoneMotionLink(); bl; bl = bl->next) {
      for (unsigned int i = 0; i < numCases; i++) {
         if (strncmp(bl->boneMotion.name, cases[i].name, 14) == 0) {
            checked++;
            const BoneKeyFrame &kf = bl->boneMotion.keyFrameList[0];
            if (cases[i].x1 == cases[i].y1 && cases[i].x2 == cases[i].y2) {
               if (!kf.linear[0] || kf.interpolationTable[0] != NULL) {
                  fprintf(stderr, "FAIL [%s]: expected linear fast path\n", cases[i].name);
                  ok = false;
               }
            } else {
               if (!checkTable(cases[i].name, kf.interpolationTable[0],
                               cases[i].x1, cases[i].y1, cases[i].x2, cases[i].y2, 1e-4f))
                  ok = false;
            }
         }
      }
   }
   if (checked != numCases) {
      fprintf(stderr, "FAIL: checked %u bone cases, expected %u\n", checked, numCases);
      return false;
   }
   return ok;
}

bool testCameraCurves()
{
   std::vector<unsigned char> buf(
      sizeof(VMDFile_Header) + 3 * sizeof(unsigned int) + sizeof(VMDFile_CameraFrame), 0);
   unsigned char *p = buf.data();

   VMDFile_Header hdr;
   memset(&hdr, 0, sizeof(hdr));
   memcpy(hdr.header, "Vocaloid Motion Data 0002", 25);
   memcpy(p, &hdr, sizeof(hdr));
   p += sizeof(hdr);

   unsigned int zero = 0;
   memcpy(p, &zero, sizeof(zero)); p += sizeof(zero); /* bone frames */
   memcpy(p, &zero, sizeof(zero)); p += sizeof(zero); /* face frames */
   unsigned int numCam = 1;
   memcpy(p, &numCam, sizeof(numCam)); p += sizeof(numCam);

   VMDFile_CameraFrame cf;
   memset(&cf, 0, sizeof(cf));
   cf.keyFrame = 3;
   cf.distance = -30.0f;
   cf.viewAngle = 30;
   /* Camera interpolation byte order per channel is [x1, x2, y1, y2] */
   const int params[6][4] = {
      {127, 0, 0, 127},
      {127, 127, 0, 0},
      {0, 0, 127, 127},
      {0, 127, 127, 0},
      {126, 0, 0, 127},
      {20, 107, 20, 107},
   };
   for (int ch = 0; ch < 6; ch++) {
      cf.interpolation[ch * 4 + 0] = (char)params[ch][0];
      cf.interpolation[ch * 4 + 1] = (char)params[ch][1];
      cf.interpolation[ch * 4 + 2] = (char)params[ch][2];
      cf.interpolation[ch * 4 + 3] = (char)params[ch][3];
   }
   memcpy(p, &cf, sizeof(cf));

   VMD vmd;
   if (!vmd.parse(buf.data(), (unsigned long)buf.size())) {
      fprintf(stderr, "FAIL: VMD::parse failed on synthetic camera VMD\n");
      return false;
   }
   CameraMotion *cm = vmd.getCameraMotion();
   if (cm == NULL || cm->numKeyFrame != 1) {
      fprintf(stderr, "FAIL: expected 1 camera keyframe\n");
      return false;
   }

   bool ok = true;
   const CameraKeyFrame &kf = cm->keyFrameList[0];
   for (int ch = 0; ch < 5; ch++) {
      char label[32];
      snprintf(label, sizeof(label), "camera_ch%d", ch);
      if (!checkTable(label, kf.interpolationTable[ch],
                      params[ch][0], params[ch][2], params[ch][1], params[ch][3], 1e-4f))
         ok = false;
   }
   if (!kf.linear[5] || kf.interpolationTable[5] != NULL) {
      fprintf(stderr, "FAIL [camera_ch5]: expected linear fast path\n");
      ok = false;
   }
   return ok;
}

bool testBundledSleepyVMD(const char *path)
{
   VMD vmd;
   if (!vmd.load(path)) {
      fprintf(stderr, "FAIL: VMD::load failed on %s\n", path);
      return false;
   }
   for (BoneMotionLink *bl = vmd.getBoneMotionLink(); bl; bl = bl->next) {
      if (strcmp(bl->boneMotion.name, "\xe9\xa6\x96") != 0)
         continue;
      for (unsigned int k = 0; k < bl->boneMotion.numKeyFrame; k++) {
         const BoneKeyFrame &kf = bl->boneMotion.keyFrameList[k];
         if (kf.keyFrame == 90.0f) {
            return checkTable("28_sleepy_neck_kf90_rot", kf.interpolationTable[3], 0, 127, 0, 127, 1e-4f);
         }
      }
   }
   fprintf(stderr, "FAIL: target keyframe not found in %s\n", path);
   return false;
}

} /* namespace */

int main(int argc, char **argv)
{
   const char *sleepyPath = (argc > 1) ? argv[1] : "Release/AppData/motion/28_sleepy.vmd";
   bool ok = true;
   ok = testBoneCurves() && ok;
   ok = testCameraCurves() && ok;
   ok = testBundledSleepyVMD(sleepyPath) && ok;
   if (!ok)
      return 1;
   printf("PASS: 14/14 VMD Bezier interpolation checks passed (7 bone, 6 camera, 1 bundled VMD)\n");
   return 0;
}
