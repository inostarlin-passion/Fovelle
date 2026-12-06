# libheif 1.23.7 drops the NCLX profile while converting a decoded sequence
# sample to RGB even when output_image_nclx_profile_passthrough is enabled.
set(source "${SOURCE_DIR}/libheif/api/libheif/heif_sequences.cc")
file(READ "${source}" code)
set(marker "Preserve the encoded primaries and transfer on the converted RGB sample.")
if(NOT code MATCHES "${marker}")
    set(before [=[    *out_img = new heif_image();
    (*out_img)->image = std::move(img);]=])
    string(FIND "${code}" "${before}" offset)
    if(offset EQUAL -1)
        message(FATAL_ERROR "Could not apply the libheif sequence color-profile fix")
    endif()
    set(after [=[    // Preserve the encoded primaries and transfer on the converted RGB sample.
    if (colorspace == heif_colorspace_RGB && opts->output_image_nclx_profile_passthrough &&
        !opts->output_image_nclx_profile && (*decodingResult)->has_nclx_color_profile()) {
      auto profile = (*decodingResult)->get_color_profile_nclx();
      profile.set_matrix_coefficients(0);
      profile.set_full_range_flag(true);
      img->set_color_profile_nclx(profile);
    }
    *out_img = new heif_image();
    (*out_img)->image = std::move(img);]=])
    string(REPLACE "${before}" "${after}" code "${code}")
    file(WRITE "${source}" "${code}")
endif()

# Expose libheif's physical sample count and reject edit lists that cannot be
# represented by its media timeline and whole-track repetition API.
set(track_header "${SOURCE_DIR}/libheif/sequences/track.h")
file(READ "${track_header}" header)
if(NOT header MATCHES "fovelle_playable_sample_count")
    set(before "uint32_t get_number_of_repetitions() const { return m_num_repetitions; }")
    string(FIND "${header}" "${before}" offset)
    if(offset EQUAL -1)
        message(FATAL_ERROR "Could not add the libheif track sample count")
    endif()
    string(REPLACE "${before}" "${before}\n  uint32_t fovelle_playable_sample_count() const;"
        header "${header}")
    file(WRITE "${track_header}" "${header}")
endif()
if(NOT code MATCHES "fovelle_heif_track_sample_count")
    file(APPEND "${source}" [=[

uint32_t Track::fovelle_playable_sample_count() const
{
  if (!m_elst) {
    return m_num_samples;
  }
  if (m_elst->num_entries() != 1) {
    return 0;
  }
  const auto edit = m_elst->get_entry(0);
  if (edit.media_time != 0 || edit.media_rate_integer != 1 || edit.media_rate_fraction != 0) {
    return 0;
  }
  if (m_elst->is_repeat_mode()) {
    return m_num_repetitions ? m_num_samples : 0;
  }
  const auto movie_timescale = m_heif_context->get_sequence_timescale();
  const auto media_timescale = get_timescale();
  if (!movie_timescale || !media_timescale ||
      static_cast<long double>(edit.segment_duration) * media_timescale !=
          static_cast<long double>(m_mdhd->get_duration()) * movie_timescale) {
    return 0;
  }
  return m_num_samples;
}

extern "C" uint32_t fovelle_heif_track_sample_count(const heif_track* track)
{
  return track->track->fovelle_playable_sample_count();
}
]=])
endif()

if(NOT header MATCHES "fovelle_display_matrix")
    set(before "uint32_t fovelle_playable_sample_count() const;")
    string(REPLACE "${before}" "${before}\n  void fovelle_display_matrix(double* matrix) const;"
        header "${header}")
    file(WRITE "${track_header}" "${header}")
endif()
if(NOT code MATCHES "fovelle_heif_track_display_matrix")
    file(APPEND "${source}" [=[

void Track::fovelle_display_matrix(double* matrix) const
{
  for (int i = 0; i < 9; ++i) {
    matrix[i] = m_tkhd->get_matrix_element(i);
  }
}

extern "C" void fovelle_heif_track_display_matrix(const heif_track* track, double* matrix)
{
  track->track->fovelle_display_matrix(matrix);
}
]=])
endif()

set(boxes "${SOURCE_DIR}/libheif/sequences/seq_boxes.cc")
file(READ "${boxes}" code)
set(before [=[double Box_tkhd::get_matrix_element(int idx) const
{
  if (idx == 8) {
    return 1.0;
  }

  return m_matrix[idx] / double(0x10000);
}]=])
set(after [=[double Box_tkhd::get_matrix_element(int idx) const
{
  // Track matrices use signed 16.16 values and a signed 2.30 last column.
  const auto divisor = (idx % 3 == 2) ? 0x40000000 : 0x10000;
  return static_cast<int32_t>(m_matrix[idx]) / double(divisor);
}]=])
if(NOT code MATCHES "Track matrices use signed")
    string(FIND "${code}" "${before}" offset)
    if(offset EQUAL -1)
        message(FATAL_ERROR "Could not fix libheif's signed track matrix")
    endif()
    string(REPLACE "${before}" "${after}" code "${code}")
    file(WRITE "${boxes}" "${code}")
endif()
