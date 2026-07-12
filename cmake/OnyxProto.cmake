#[[
onyx_add_proto_library(<target>
  PROTO <file> IMPORT_DIR <dir>
  PROTOC_TARGET <tgt> GRPC_PLUGIN_TARGET <tgt> PROTOBUF_LIB <tgt> GRPC_LIB <tgt>
  [IMPORT_PROTOS <file>...])

Generates protobuf + gRPC C++ stubs for a single .proto file and wraps them
in a static library target linked against protobuf and gRPC. <file> must live
under <dir>; the generated tree mirrors that relative path (matching the
#include paths used by consumers, e.g. "onyx/v1/onyx.pb.h").

IMPORT_PROTOS lists other .proto files under <dir> that <file> imports.
They are not code-genned by this call (the importing target must link
against the library that generates their stubs) but are added to the custom
command's DEPENDS so editing an imported .proto retriggers codegen here too.

The protoc / plugin / library targets are passed in by the caller so that
codegen always uses the executables that match the protobuf library being
linked - the brew targets in the find_package path, the in-build targets in
the FetchContent fallback. A system protoc on PATH is never used.
#]]
function(onyx_add_proto_library TARGET_NAME)
  set(one_value_args PROTO IMPORT_DIR PROTOC_TARGET GRPC_PLUGIN_TARGET PROTOBUF_LIB GRPC_LIB)
  set(multi_value_args IMPORT_PROTOS)
  cmake_parse_arguments(ARG "" "${one_value_args}" "${multi_value_args}" ${ARGN})

  get_filename_component(proto_abs "${ARG_PROTO}" ABSOLUTE)
  file(RELATIVE_PATH proto_rel "${ARG_IMPORT_DIR}" "${proto_abs}")
  get_filename_component(proto_rel_we "${proto_rel}" DIRECTORY)
  get_filename_component(proto_stem "${proto_rel}" NAME_WE)
  set(proto_out_stem "${proto_rel_we}/${proto_stem}")

  set(gen_dir "${CMAKE_BINARY_DIR}/generated")
  file(MAKE_DIRECTORY "${gen_dir}/${proto_rel_we}")

  set(pb_cc "${gen_dir}/${proto_out_stem}.pb.cc")
  set(pb_h "${gen_dir}/${proto_out_stem}.pb.h")
  set(grpc_cc "${gen_dir}/${proto_out_stem}.grpc.pb.cc")
  set(grpc_h "${gen_dir}/${proto_out_stem}.grpc.pb.h")

  add_custom_command(
    OUTPUT "${pb_cc}" "${pb_h}" "${grpc_cc}" "${grpc_h}"
    COMMAND
      "$<TARGET_FILE:${ARG_PROTOC_TARGET}>" --cpp_out=${gen_dir} --grpc_out=${gen_dir}
      --plugin=protoc-gen-grpc=$<TARGET_FILE:${ARG_GRPC_PLUGIN_TARGET}> -I "${ARG_IMPORT_DIR}"
      "${proto_abs}"
    DEPENDS "${proto_abs}" ${ARG_IMPORT_PROTOS} ${ARG_PROTOC_TARGET} ${ARG_GRPC_PLUGIN_TARGET}
    COMMENT "Generating protobuf/gRPC C++ stubs for ${proto_rel}"
    VERBATIM
  )

  add_library(${TARGET_NAME} STATIC "${pb_cc}" "${pb_h}" "${grpc_cc}" "${grpc_h}")
  target_include_directories(${TARGET_NAME} PUBLIC "${gen_dir}")
  target_link_libraries(${TARGET_NAME} PUBLIC ${ARG_PROTOBUF_LIB} ${ARG_GRPC_LIB})
  set_target_properties(${TARGET_NAME} PROPERTIES POSITION_INDEPENDENT_CODE ON)
endfunction()
