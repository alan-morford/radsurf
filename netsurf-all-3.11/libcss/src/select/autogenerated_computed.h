/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2017 The NetSurf Project
 */


struct css_computed_style_i {
/*
 * Property                       Size (bits)     Size (bytes)
 * ---                            ---             ---
 * align_content                    4             
 * align_items                      4             
 * align_self                       4             
 * aspect_ratio                     2               4
 * background_attachment            2             
 * background_color                 2               4
 * background_image                 1             sizeof(ptr)
 * background_position              1 + 10          8
 * background_repeat                3             
 * border_bottom_color              2               4
 * border_bottom_style              4             
 * border_bottom_width              3 + 5           4
 * border_collapse                  2             
 * border_left_color                2               4
 * border_left_style                4             
 * border_left_width                3 + 5           4
 * border_right_color               2               4
 * border_right_style               4             
 * border_right_width               3 + 5           4
 * border_spacing                   1 + 10          8
 * border_top_color                 2               4
 * border_top_style                 4             
 * border_top_width                 3 + 5           4
 * bottom                           2 + 5           4
 * box_sizing                       2             
 * break_after                      4             
 * break_before                     4             
 * break_inside                     4             
 * caption_side                     2             
 * clear                            3             
 * clip                             6 + 20         16
 * color                            1               4
 * color_scheme                     2             
 * column_count                     2               4
 * column_fill                      2             
 * column_gap                       2 + 5           4
 * column_rule_color                2               4
 * column_rule_style                4             
 * column_rule_width                3 + 5           4
 * column_span                      2             
 * column_width                     2 + 5           4
 * container_name                   1             sizeof(ptr)
 * container_type                   2             
 * direction                        2             
 * display                          5             
 * empty_cells                      2             
 * fill                             2               4
 * fill_opacity                     1               4
 * flex_basis                       2 + 5           4
 * flex_direction                   3             
 * flex_grow                        1               4
 * flex_shrink                      1               4
 * flex_wrap                        2             
 * float                            2             
 * font_size                        4 + 5           4
 * font_style                       2             
 * font_variant                     2             
 * font_weight                      4             
 * grid_auto_columns                1             sizeof(ptr)
 * grid_auto_flow                   1             sizeof(ptr)
 * grid_auto_rows                   1             sizeof(ptr)
 * grid_column_end                  1             sizeof(ptr)
 * grid_column_start                1             sizeof(ptr)
 * grid_row_end                     1             sizeof(ptr)
 * grid_row_start                   1             sizeof(ptr)
 * grid_template_areas              1             sizeof(ptr)
 * grid_template_columns            1             sizeof(ptr)
 * grid_template_rows               1             sizeof(ptr)
 * height                           2 + 5           4
 * justify_content                  4             
 * justify_items                    1             sizeof(ptr)
 * justify_self                     1             sizeof(ptr)
 * left                             2 + 5           4
 * letter_spacing                   2 + 5           4
 * line_clamp                       4             
 * line_height                      2 + 5           4
 * list_style_image                 1             sizeof(ptr)
 * list_style_position              2             
 * list_style_type                  6             
 * margin_bottom                    2 + 5           4
 * margin_left                      2 + 5           4
 * margin_right                     2 + 5           4
 * margin_top                       2 + 5           4
 * max_height                       2 + 5           4
 * max_width                        2 + 5           4
 * min_height                       2 + 5           4
 * min_width                        2 + 5           4
 * ns_bg_size_h                     1 + 5           4
 * ns_bg_size_w                     1 + 5           4
 * ns_clip                          1             sizeof(ptr)
 * ns_gradient                      1             sizeof(ptr)
 * ns_irotate                       1 + 5           4
 * ns_iscale_x                      1 + 5           4
 * ns_iscale_y                      1 + 5           4
 * ns_itrans_x                      1 + 5           4
 * ns_itrans_y                      1 + 5           4
 * ns_objpos_x                      1 + 5           4
 * ns_objpos_y                      1 + 5           4
 * ns_outline_offset                1 + 5           4
 * ns_radius_bl                     1 + 5           4
 * ns_radius_br                     1 + 5           4
 * ns_radius_tl                     1 + 5           4
 * ns_radius_tr                     1 + 5           4
 * ns_rotate                        1 + 5           4
 * ns_shadow                        1             sizeof(ptr)
 * ns_torigin_x                     1 + 5           4
 * ns_torigin_y                     1 + 5           4
 * ns_translate_x                   1 + 5           4
 * ns_translate_y                   1 + 5           4
 * ns_tscale_x                      1 + 5           4
 * ns_tscale_y                      1 + 5           4
 * ns_tshadow                       1             sizeof(ptr)
 * ns_tskew                         1 + 5           4
 * object_fit                       3             
 * opacity                          1               4
 * order                            1               4
 * orphans                          1               4
 * outline_color                    2               4
 * outline_style                    4             
 * outline_width                    3 + 5           4
 * overflow_wrap                    2             
 * overflow_x                       3             
 * overflow_y                       3             
 * padding_bottom                   1 + 5           4
 * padding_left                     1 + 5           4
 * padding_right                    1 + 5           4
 * padding_top                      1 + 5           4
 * page_break_after                 3             
 * page_break_before                3             
 * page_break_inside                2             
 * pointer_events                   2             
 * position                         3             
 * right                            2 + 5           4
 * row_gap                          2 + 5           4
 * scrollbar_width                  2             
 * stroke                           2               4
 * stroke_opacity                   1               4
 * table_layout                     2             
 * text_align                       4             
 * text_decoration                  5             
 * text_indent                      1 + 5           4
 * text_overflow                    2             
 * text_transform                   3             
 * top                              2 + 5           4
 * unicode_bidi                     2             
 * vertical_align                   4 + 5           4
 * visibility                       2             
 * white_space                      3             
 * widows                           1               4
 * width                            2 + 5           4
 * word_break                       3             
 * word_spacing                     2 + 5           4
 * writing_mode                     2             
 * z_index                          2               4
 * 
 * Encode content as an array of content items, terminated with a blank entry.
 * 
 * content                          2             sizeof(ptr)
 * 
 * Encode counter_increment as an array of name, value pairs, terminated with a
 * blank entry.
 * 
 * counter_increment                1             sizeof(ptr)
 * 
 * Encode counter_reset as an array of name, value pairs, terminated with a
 * blank entry.
 * 
 * counter_reset                    1             sizeof(ptr)
 * 
 * Encode cursor uri(s) as an array of string objects, terminated with a blank
 * entry
 * 
 * cursor                           6             sizeof(ptr)
 * 
 * Encode font family as an array of string objects, terminated with a blank
 * entry.
 * 
 * font_family                      3             sizeof(ptr)
 * 
 * Encode quotes as an array of string objects, terminated with a blank entry.
 * 
 * quotes                           1             sizeof(ptr)
 * 
 * ---                            ---             ---
 *                                653 bits        340 + 25sizeof(ptr) bytes
 *                                ===================
 *                                422 + 25sizeof(ptr) bytes
 * 
 * Bit allocations:
 * 
 * 0  bbbbbbbboooooooorrrrrrrrdddddddd
 * border_top_width; border_right_width; border_left_width; border_bottom_width
 * 
 * 1  fffffffffooooooooccccccccwwwwwww
 * font_size; outline_width; column_rule_width; word_spacing
 * 
 * 2  cccccccccccccccccccccccccctttttt
 * clip; text_indent
 * 
 * 3  wwwwwwwtttttttrrrrrrriiiiiiieeee
 * width; top; row_gap; right; text_align
 * 
 * 4  mmmmmmmiiiiiiiaaaaaaaxxxxxxxoooo
 * min_width; min_height; max_width; max_height; outline_style
 * 
 * 5  mmmmmmmaaaaaaarrrrrrrgggggggllll
 * margin_top; margin_right; margin_left; margin_bottom; line_clamp
 * 
 * 6  llllllleeeeeeefffffffhhhhhhhjjjj
 * line_height; letter_spacing; left; height; justify_content
 * 
 * 7  fffffffcccccccooooooobbbbbbbnnnn
 * flex_basis; column_width; column_gap; bottom; font_weight
 * 
 * 8  nnnnnnllllllcccccctttttdddddoooo
 * ns_bg_size_h; list_style_type; cursor; text_decoration; display;
 * column_rule_style
 * 
 * 9  bbbbrrrreeeeooooddddllllttttaaaa
 * break_inside; break_before; break_after; border_top_style;
 * border_right_style; border_left_style; border_bottom_style; align_self
 * 
 * 10 aaaallllwwwhhhtttpppgggeeeooovvv
 * align_items; align_content; word_break; white_space; text_transform;
 * position; page_break_before; page_break_after; overflow_y; overflow_x
 * 
 * 11 ppppppaaaaaaddddddiiiiiinnnnnnzz
 * padding_top; padding_right; padding_left; padding_bottom; ns_tskew; z_index
 * 
 * 12 nnnnnnssssssttttttrrrrrrooooooww
 * ns_tscale_y; ns_tscale_x; ns_translate_y; ns_translate_x; ns_torigin_y;
 * writing_mode
 * 
 * 13 nnnnnnssssssrrrrrraaaaaaddddddvv
 * ns_torigin_x; ns_rotate; ns_radius_tr; ns_radius_tl; ns_radius_br; visibility
 * 
 * 14 nnnnnnssssssoooooobbbbbbiiiiiiuu
 * ns_radius_bl; ns_outline_offset; ns_objpos_y; ns_objpos_x; ns_itrans_y;
 * unicode_bidi
 * 
 * 15 nnnnnnssssssiiiiiirrrrrrbbbbbbtt
 * ns_itrans_x; ns_iscale_y; ns_iscale_x; ns_irotate; ns_bg_size_w;
 * text_overflow
 * 
 * 16 ffoolleeiimmddccnnuurrCCttssaabb
 * font_variant; font_style; float; flex_wrap; fill; empty_cells; direction;
 * content; container_type; column_span; column_rule_color; column_fill;
 * column_count; color_scheme; caption_side; box_sizing
 * 
 * 17 bbbbbbbbbbbaaaaaaaaaaavvvvvvvvvw
 * border_spacing; background_position; vertical_align; widows
 * 
 * 18 oooffflllcccbbbttssrrppaavvuuiik
 * object_fit; font_family; flex_direction; clear; background_repeat;
 * table_layout; stroke; scrollbar_width; pointer_events; page_break_inside;
 * overflow_wrap; outline_color; list_style_position; stroke_opacity
 * 
 * 19 bboorrddeeaaccssqpOinhgltjumGRwI
 * border_top_color; border_right_color; border_left_color; border_collapse;
 * border_bottom_color; background_color; background_attachment; aspect_ratio;
 * quotes; orphans; order; opacity; ns_tshadow; ns_shadow; ns_gradient;
 * ns_clip; list_style_image; justify_self; justify_items; grid_template_rows;
 * grid_template_columns; grid_template_areas; grid_row_start; grid_row_end
 * 
 * 20 gridaflocunCb...................
 * grid_column_start; grid_column_end; grid_auto_rows; grid_auto_flow;
 * grid_auto_columns; flex_shrink; flex_grow; fill_opacity; counter_reset;
 * counter_increment; container_name; color; background_image
 */
	uint32_t bits[21];
	
	css_fixed aspect_ratio;
	css_color background_color;
	lwc_string *background_image;
	css_fixed background_position_a;
	css_fixed background_position_b;
	css_color border_bottom_color;
	css_fixed border_bottom_width;
	css_color border_left_color;
	css_fixed border_left_width;
	css_color border_right_color;
	css_fixed border_right_width;
	css_fixed border_spacing_a;
	css_fixed border_spacing_b;
	css_color border_top_color;
	css_fixed border_top_width;
	css_fixed bottom;
	css_fixed clip_a;
	css_fixed clip_b;
	css_fixed clip_c;
	css_fixed clip_d;
	css_color color;
	int32_t column_count;
	css_fixed column_gap;
	css_color column_rule_color;
	css_fixed column_rule_width;
	css_fixed column_width;
	lwc_string *container_name;
	css_color fill;
	css_fixed fill_opacity;
	css_fixed flex_basis;
	css_fixed flex_grow;
	css_fixed flex_shrink;
	css_fixed font_size;
	lwc_string *grid_auto_columns;
	lwc_string *grid_auto_flow;
	lwc_string *grid_auto_rows;
	lwc_string *grid_column_end;
	lwc_string *grid_column_start;
	lwc_string *grid_row_end;
	lwc_string *grid_row_start;
	lwc_string *grid_template_areas;
	lwc_string *grid_template_columns;
	lwc_string *grid_template_rows;
	css_fixed height;
	lwc_string *justify_items;
	lwc_string *justify_self;
	css_fixed left;
	css_fixed letter_spacing;
	css_fixed line_height;
	lwc_string *list_style_image;
	css_fixed margin_bottom;
	css_fixed margin_left;
	css_fixed margin_right;
	css_fixed margin_top;
	css_fixed max_height;
	css_fixed max_width;
	css_fixed min_height;
	css_fixed min_width;
	css_fixed ns_bg_size_h;
	css_fixed ns_bg_size_w;
	lwc_string *ns_clip;
	lwc_string *ns_gradient;
	css_fixed ns_irotate;
	css_fixed ns_iscale_x;
	css_fixed ns_iscale_y;
	css_fixed ns_itrans_x;
	css_fixed ns_itrans_y;
	css_fixed ns_objpos_x;
	css_fixed ns_objpos_y;
	css_fixed ns_outline_offset;
	css_fixed ns_radius_bl;
	css_fixed ns_radius_br;
	css_fixed ns_radius_tl;
	css_fixed ns_radius_tr;
	css_fixed ns_rotate;
	lwc_string *ns_shadow;
	css_fixed ns_torigin_x;
	css_fixed ns_torigin_y;
	css_fixed ns_translate_x;
	css_fixed ns_translate_y;
	css_fixed ns_tscale_x;
	css_fixed ns_tscale_y;
	lwc_string *ns_tshadow;
	css_fixed ns_tskew;
	css_fixed opacity;
	int32_t order;
	int32_t orphans;
	css_color outline_color;
	css_fixed outline_width;
	css_fixed padding_bottom;
	css_fixed padding_left;
	css_fixed padding_right;
	css_fixed padding_top;
	css_fixed right;
	css_fixed row_gap;
	css_color stroke;
	css_fixed stroke_opacity;
	css_fixed text_indent;
	css_fixed top;
	css_fixed vertical_align;
	int32_t widows;
	css_fixed width;
	css_fixed word_spacing;
	int32_t z_index;
	
	struct css_var_map *vars; /* custom properties (var()) */
};

struct css_computed_style {
	struct css_computed_style_i i;
	
	css_computed_content_item *content;
	css_computed_counter *counter_increment;
	css_computed_counter *counter_reset;
	lwc_string **cursor;
	lwc_string **font_family;
	lwc_string **quotes;
	
	struct css_computed_style *next;
	uint32_t count;
	uint32_t bin;
};
