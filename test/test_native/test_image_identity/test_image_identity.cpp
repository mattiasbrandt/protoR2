// =============================================================================
// test/test_native/test_image_identity/test_image_identity.cpp
//
// The image identity reader (include/image_identity.h) on fixture bytes laid
// out as an ESP32 app image: the 24-byte image header, the first segment's
// 8-byte header, the app description, then the marker. It tells the two
// firmwares apart, returns the marker's version whatever the app description
// says, and reads a truncated or foreign file as unknown.
// =============================================================================
#include <unity.h>

#include <string.h>

#include "image_identity.h"

namespace {

uint8_t g_image[4096];

// An image whose marker reads `marker`, `markerLength` bytes including its
// embedded and trailing NULs. The app description carries a -dirty version
// and a project name, as every real build's does.
void buildImage(const char* marker, size_t markerLength) {
    memset(g_image, 0xA5, sizeof(g_image));
    g_image[0] = 0xE9;
    const uint8_t descMagic[] = {0x32, 0x54, 0xCD, 0xAB};
    memcpy(g_image + 32, descMagic, sizeof(descMagic));
    memset(g_image + 48, 0, 32);
    strcpy((char*)g_image + 48, "v1.11.1-76-g35c3d376-dirty");
    memset(g_image + 80, 0, 32);
    strcpy((char*)g_image + 80, "protoR2");
    memset(g_image + kImageMarkerOffset, 0, kImageMarkerBytes);
    memcpy(g_image + kImageMarkerOffset, marker, markerLength);
}

const char kDomeMarker[] = "PA-FW:protor2astropixels\0v1.12.0-3-gabc1234";
const char kBodyMarker[] = "PA-FW:protor2\0v1.12.0";

}  // namespace

void setUp(void) {
}

void tearDown(void) {
}

void test_the_dome_image_reads_as_protor2astropixels_with_its_version(void) {
    buildImage(kDomeMarker, sizeof(kDomeMarker));
    const ImageIdentity id = imageIdentityRead(g_image, sizeof(g_image));
    TEST_ASSERT_EQUAL_INT((int)ImageFirmware::kProtor2Astropixels, (int)id.firmware);
    TEST_ASSERT_EQUAL_STRING("v1.12.0-3-gabc1234", id.version);
    TEST_ASSERT_EQUAL_STRING("protor2astropixels", imageFirmwareName(id.firmware));
}

void test_the_body_image_reads_as_protor2_with_its_version(void) {
    buildImage(kBodyMarker, sizeof(kBodyMarker));
    const ImageIdentity id = imageIdentityRead(g_image, sizeof(g_image));
    TEST_ASSERT_EQUAL_INT((int)ImageFirmware::kProtor2, (int)id.firmware);
    TEST_ASSERT_EQUAL_STRING("v1.12.0", id.version);
    TEST_ASSERT_EQUAL_STRING("protor2", imageFirmwareName(id.firmware));
}

void test_the_first_upload_chunk_is_enough(void) {
    // The multipart parser hands the upload over in FILE_CHUNK_SIZE pieces, so
    // the first chunk a handler sees is 2,048 B of a real image.
    buildImage(kDomeMarker, sizeof(kDomeMarker));
    TEST_ASSERT_TRUE(kImageIdentityPrefixBytes <= 2048);
    const ImageIdentity id = imageIdentityRead(g_image, kImageIdentityPrefixBytes);
    TEST_ASSERT_EQUAL_INT((int)ImageFirmware::kProtor2Astropixels, (int)id.firmware);
}

void test_a_truncated_file_is_unknown(void) {
    buildImage(kDomeMarker, sizeof(kDomeMarker));
    const ImageIdentity cut = imageIdentityRead(g_image, kImageIdentityPrefixBytes - 1);
    TEST_ASSERT_EQUAL_INT((int)ImageFirmware::kUnknown, (int)cut.firmware);
    TEST_ASSERT_EQUAL_STRING("", cut.version);
    TEST_ASSERT_EQUAL_INT((int)ImageFirmware::kUnknown, (int)imageIdentityRead(g_image, 0).firmware);
    TEST_ASSERT_EQUAL_INT((int)ImageFirmware::kUnknown, (int)imageIdentityRead(nullptr, 4096).firmware);
    TEST_ASSERT_EQUAL_STRING("unknown", imageFirmwareName(cut.firmware));
}

void test_a_foreign_file_is_unknown(void) {
    // Not an ESP32 app image at all.
    buildImage(kDomeMarker, sizeof(kDomeMarker));
    g_image[0] = 0x7F;
    TEST_ASSERT_EQUAL_INT((int)ImageFirmware::kUnknown, (int)imageIdentityRead(g_image, sizeof(g_image)).firmware);

    // An app image with no app description where one belongs.
    buildImage(kDomeMarker, sizeof(kDomeMarker));
    g_image[32] = 0;
    TEST_ASSERT_EQUAL_INT((int)ImageFirmware::kUnknown, (int)imageIdentityRead(g_image, sizeof(g_image)).firmware);

    // An app image with no marker: AstroPixelsPlus, or a build from before it.
    buildImage("", 0);
    memset(g_image + kImageMarkerOffset, 0x41, kImageMarkerBytes);
    TEST_ASSERT_EQUAL_INT((int)ImageFirmware::kUnknown, (int)imageIdentityRead(g_image, sizeof(g_image)).firmware);
}

void test_a_marker_naming_another_firmware_or_no_version_is_unknown(void) {
    const char other[] = "PA-FW:protor2x\0v1.12.0";
    buildImage(other, sizeof(other));
    TEST_ASSERT_EQUAL_INT((int)ImageFirmware::kUnknown, (int)imageIdentityRead(g_image, sizeof(g_image)).firmware);

    const char noVersion[] = "PA-FW:protor2astropixels\0";
    buildImage(noVersion, sizeof(noVersion));
    TEST_ASSERT_EQUAL_INT((int)ImageFirmware::kUnknown, (int)imageIdentityRead(g_image, sizeof(g_image)).firmware);

    // A version holding a character /api/status would have to escape.
    const char quoted[] = "PA-FW:protor2\0v1.12.0+\"x\"";
    buildImage(quoted, sizeof(quoted));
    TEST_ASSERT_EQUAL_INT((int)ImageFirmware::kUnknown, (int)imageIdentityRead(g_image, sizeof(g_image)).firmware);
    const char slashed[] = "PA-FW:protor2\0v1.12.0\\x";
    buildImage(slashed, sizeof(slashed));
    TEST_ASSERT_EQUAL_INT((int)ImageFirmware::kUnknown, (int)imageIdentityRead(g_image, sizeof(g_image)).firmware);

    // A version that runs to the marker's end with no terminator.
    buildImage(kDomeMarker, sizeof(kDomeMarker));
    memset(g_image + kImageMarkerOffset + 25, 'v', kImageMarkerBytes - 25);
    TEST_ASSERT_EQUAL_INT((int)ImageFirmware::kUnknown, (int)imageIdentityRead(g_image, sizeof(g_image)).firmware);
}

void test_the_version_comes_from_the_marker_not_the_app_description(void) {
    buildImage(kBodyMarker, sizeof(kBodyMarker));
    const ImageIdentity id = imageIdentityRead(g_image, sizeof(g_image));
    TEST_ASSERT_EQUAL_STRING("v1.12.0", id.version);
    TEST_ASSERT_NULL(strstr(id.version, "dirty"));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_the_dome_image_reads_as_protor2astropixels_with_its_version);
    RUN_TEST(test_the_body_image_reads_as_protor2_with_its_version);
    RUN_TEST(test_the_first_upload_chunk_is_enough);
    RUN_TEST(test_a_truncated_file_is_unknown);
    RUN_TEST(test_a_foreign_file_is_unknown);
    RUN_TEST(test_a_marker_naming_another_firmware_or_no_version_is_unknown);
    RUN_TEST(test_the_version_comes_from_the_marker_not_the_app_description);
    return UNITY_END();
}
