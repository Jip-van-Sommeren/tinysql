cmake_minimum_required(VERSION 3.20)

project(db VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_EXTENSIONS OFF)

function(db_configure_target target_name usage_requirement)
    target_compile_features(${target_name} ${usage_requirement} cxx_std_23)
    target_include_directories(${target_name} ${usage_requirement}
        ${CMAKE_CURRENT_SOURCE_DIR}/src
    )

    if(MSVC)
        target_compile_options(${target_name} PRIVATE /W4 /permissive-)
    else()
        target_compile_options(${target_name} PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
            -Wconversion
        )
    endif()
endfunction()



add_library(db_core
    src/db_sql_lexer.cpp
    src/db_sql_parser.cpp
    src/db_buffer_manager.cpp
    src/db_database.cpp
    src/db_decimal.cpp
    src/db_expression_evaluator.cpp
    src/db_linux_file.cpp
    src/db_journal_file.cpp
    src/db_page_factory.cpp
    src/db_query_executor.cpp
    src/db_query_validator.cpp
    src/db_read.cpp
    src/db_row_validator.cpp
    src/db_storage_engine.cpp
    src/db_statement_recovery.cpp
    src/db_table.cpp
    src/db_write.cpp
    src/db_page_file.cpp
    src/db_constraint_validator.cpp
    src/db_index.cpp
    src/db_index_codec.cpp
    src/db_index_bulk.cpp
)

find_package(PkgConfig REQUIRED)
pkg_check_modules(UUID REQUIRED IMPORTED_TARGET uuid)
find_package(ZLIB REQUIRED)

target_link_libraries(db_core PRIVATE PkgConfig::UUID ZLIB::ZLIB)
db_configure_target(db_core PUBLIC)

add_executable(db src/main.cpp)
db_configure_target(db PRIVATE)
target_link_libraries(db PRIVATE db_core)

include(CTest)
if(BUILD_TESTING)
    add_executable(db_subquery_parser_test tests/db_subquery_parser_test.cpp)
    db_configure_target(db_subquery_parser_test PRIVATE)
    target_link_libraries(db_subquery_parser_test PRIVATE db_core)
    add_test(NAME db_subquery_parser_test COMMAND db_subquery_parser_test)

    add_executable(db_ddl_test tests/db_ddl_test.cpp)
    db_configure_target(db_ddl_test PRIVATE)
    target_link_libraries(db_ddl_test PRIVATE db_core)
    add_test(NAME db_ddl_test COMMAND db_ddl_test)

    add_executable(db_query_error_test tests/db_query_error_test.cpp)
    db_configure_target(db_query_error_test PRIVATE)
    target_link_libraries(db_query_error_test PRIVATE db_core)
    add_test(NAME db_query_error_test COMMAND db_query_error_test)

    add_executable(db_date_test tests/db_date_test.cpp)
    db_configure_target(db_date_test PRIVATE)
    target_link_libraries(db_date_test PRIVATE db_core)
    foreach(date_group conversion parser binding evaluator storage sql defaults indexes
            offset_conversion offset_parser offset_binding offset_evaluator offset_storage
            offset_sql offset_defaults offset_indexes cross_binding cross_evaluator cross_sql)
        add_test(NAME db_date_${date_group}_test COMMAND db_date_test ${date_group})
    endforeach()

    add_executable(db_index_mutation_test tests/db_index_mutation_test.cpp)
    db_configure_target(db_index_mutation_test PRIVATE)
    target_link_libraries(db_index_mutation_test PRIVATE db_core)
    add_test(NAME db_index_mutation_test COMMAND db_index_mutation_test)

    add_executable(db_index_insert_test tests/db_index_insert_test.cpp)
    db_configure_target(db_index_insert_test PRIVATE)
    target_link_libraries(db_index_insert_test PRIVATE db_core)
    add_test(NAME db_index_insert_test COMMAND db_index_insert_test)

    add_executable(db_index_bulk_test tests/db_index_bulk_test.cpp)
    db_configure_target(db_index_bulk_test PRIVATE)
    target_link_libraries(db_index_bulk_test PRIVATE db_core)
    target_link_options(db_index_bulk_test PRIVATE -Wl,--wrap=pwrite -Wl,--wrap=pread)
    add_test(NAME db_index_bulk_test COMMAND db_index_bulk_test)

    add_executable(db_byte_io_test tests/db_byte_io_test.cpp)
    db_configure_target(db_byte_io_test PRIVATE)
    target_link_libraries(db_byte_io_test PRIVATE db_core)
    add_test(NAME db_byte_io_test COMMAND db_byte_io_test)

    add_executable(db_linux_file_test tests/db_linux_file_test.cpp)
    db_configure_target(db_linux_file_test PRIVATE)
    target_link_libraries(db_linux_file_test PRIVATE db_core)
    target_link_options(db_linux_file_test PRIVATE
        -Wl,--wrap=open -Wl,--wrap=syscall -Wl,--wrap=pread -Wl,--wrap=pwrite
        -Wl,--wrap=fstat -Wl,--wrap=ftruncate -Wl,--wrap=fsync -Wl,--wrap=close
    )
    add_test(NAME db_linux_file_test COMMAND db_linux_file_test)

    add_executable(db_journal_file_test tests/db_journal_file_test.cpp)
    db_configure_target(db_journal_file_test PRIVATE)
    target_link_libraries(db_journal_file_test PRIVATE db_core)
    add_test(NAME db_journal_file_test COMMAND db_journal_file_test)

    add_executable(db_journal_reader_test tests/db_journal_reader_test.cpp)
    db_configure_target(db_journal_reader_test PRIVATE)
    target_link_libraries(db_journal_reader_test PRIVATE db_core)
    add_test(NAME db_journal_reader_test COMMAND db_journal_reader_test)

    add_executable(db_decimal_test tests/db_decimal_test.cpp)
    db_configure_target(db_decimal_test PRIVATE)
    target_link_libraries(db_decimal_test PRIVATE db_core)
    add_test(NAME db_decimal_test COMMAND db_decimal_test)

    add_executable(db_expression_evaluator_test tests/db_expression_evaluator_test.cpp)
    db_configure_target(db_expression_evaluator_test PRIVATE)
    target_link_libraries(db_expression_evaluator_test PRIVATE db_core)
    add_test(NAME db_expression_evaluator_test COMMAND db_expression_evaluator_test)

    add_executable(db_query_validator_test tests/db_query_validator_test.cpp)
    db_configure_target(db_query_validator_test PRIVATE)
    target_link_libraries(db_query_validator_test PRIVATE db_core)
    add_test(NAME db_query_validator_test COMMAND db_query_validator_test)

    add_executable(db_constraint_validator_test tests/db_constraint_validator_test.cpp)
    db_configure_target(db_constraint_validator_test PRIVATE)
    target_link_libraries(db_constraint_validator_test PRIVATE db_core)
    add_test(NAME db_constraint_validator_test COMMAND db_constraint_validator_test)

    add_executable(db_update_constraint_test tests/db_update_constraint_test.cpp)
    db_configure_target(db_update_constraint_test PRIVATE)
    target_link_libraries(db_update_constraint_test PRIVATE db_core)
    add_test(NAME db_update_constraint_test COMMAND db_update_constraint_test)

    add_executable(db_select_executor_test tests/db_select_executor_test.cpp)
    db_configure_target(db_select_executor_test PRIVATE)
    target_link_libraries(db_select_executor_test PRIVATE db_core)
    add_test(NAME db_select_executor_test COMMAND db_select_executor_test)

    add_executable(db_function_test tests/db_function_test.cpp)
    db_configure_target(db_function_test PRIVATE)
    target_link_libraries(db_function_test PRIVATE db_core)
    foreach(function_group text numeric aggregate distinct correlated validation)
        add_test(NAME db_function_${function_group}_test
            COMMAND db_function_test ${function_group})
    endforeach()

    add_executable(db_column_limits_test tests/db_column_limits_test.cpp)
    db_configure_target(db_column_limits_test PRIVATE)
    target_link_libraries(db_column_limits_test PRIVATE db_core)
    foreach(limit_group decimal text writes)
        add_test(NAME db_column_limits_${limit_group}_test
            COMMAND db_column_limits_test ${limit_group})
    endforeach()

    add_executable(db_group_by_having_test tests/db_group_by_having_test.cpp)
    db_configure_target(db_group_by_having_test PRIVATE)
    target_link_libraries(db_group_by_having_test PRIVATE db_core)
    add_test(NAME db_group_by_having_test COMMAND db_group_by_having_test)

    add_executable(db_order_by_limit_offset_test tests/db_order_by_limit_offset_test.cpp)
    db_configure_target(db_order_by_limit_offset_test PRIVATE)
    target_link_libraries(db_order_by_limit_offset_test PRIVATE db_core)
    foreach(query_group parser binding select aggregate)
        add_test(NAME db_order_by_limit_offset_${query_group}_test
            COMMAND db_order_by_limit_offset_test ${query_group})
    endforeach()

    add_executable(db_join_executor_test tests/db_join_executor_test.cpp)
    db_configure_target(db_join_executor_test PRIVATE)
    target_link_libraries(db_join_executor_test PRIVATE db_core)
    add_test(NAME db_join_executor_test COMMAND db_join_executor_test)

    add_executable(db_storage_cursor_test tests/db_storage_cursor_test.cpp)
    db_configure_target(db_storage_cursor_test PRIVATE)
    target_link_libraries(db_storage_cursor_test PRIVATE db_core)
    add_test(NAME db_storage_cursor_test COMMAND db_storage_cursor_test)

    add_executable(db_database_storage_test tests/db_database_storage_test.cpp)
    db_configure_target(db_database_storage_test PRIVATE)
    target_link_libraries(db_database_storage_test PRIVATE db_core)
    add_test(NAME db_database_storage_test COMMAND db_database_storage_test)

    add_executable(db_statement_recovery_test tests/db_statement_recovery_test.cpp)
    db_configure_target(db_statement_recovery_test PRIVATE)
    target_link_libraries(db_statement_recovery_test PRIVATE db_core)
    target_link_options(db_statement_recovery_test PRIVATE
        -Wl,--wrap=open -Wl,--wrap=syscall -Wl,--wrap=pwrite -Wl,--wrap=fsync
        -Wl,--wrap=ftruncate -Wl,--wrap=unlinkat -Wl,--wrap=renameat
    )
    add_test(NAME db_statement_recovery_test COMMAND db_statement_recovery_test)

    add_executable(db_power_loss_test tests/db_power_loss_test.cpp)
    db_configure_target(db_power_loss_test PRIVATE)
    target_link_libraries(db_power_loss_test PRIVATE db_core)
    target_link_options(db_power_loss_test PRIVATE
        -Wl,--wrap=syscall -Wl,--wrap=pwrite -Wl,--wrap=fsync
        -Wl,--wrap=ftruncate -Wl,--wrap=unlinkat -Wl,--wrap=renameat
    )
    add_test(NAME db_power_loss_test COMMAND db_power_loss_test)
endif()
