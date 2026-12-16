#ifndef MATRIXLIMITS_H_
#define MATRIXLIMITS_H_

/*! Limits of the matrix that the matrix model shares with the Filter file and the web server.
 *  No dependencies, so filterfile.cpp needs no matrix model to know them. */

#define MATRIX_SAMPLE_RATE 48000
#define MATRIX_NAME_LEN 16       // bytes of UTF-8: Channel and Preset names
#define MATRIX_GAIN_MIN_DB -80   // Channel gain
#define MATRIX_GAIN_MAX_DB 12

/*! Largest Preset file an import takes: above the largest one the model can write
 *  (test_matrixheap.cpp), and well below the largest free heap block of a board that has run a
 *  while (some 64 KB), because the file is received into one block. */
#define MATRIX_PRESET_MAX_BYTES 49152

#endif
