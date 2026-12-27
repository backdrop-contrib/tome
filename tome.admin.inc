<?php
/**
 * @file
 * Administration form for Tome.
 */

module_load_include('inc', 'tome', 'includes/tome.generator');

/**
 * Builds the Tome administration form.
 */
function tome_admin_form($form, &$form_state) {
  $config = config('tome.settings');

  $form['output_directory'] = array(
    '#type' => 'textfield',
    '#title' => t('Output directory'),
    '#default_value' => $config->get('output_directory'),
    '#description' => t('A relative path is resolved from the Backdrop installation directory. Absolute paths are also accepted. The directory must be outside the Backdrop web root.'),
    '#required' => TRUE,
  );

  $form['actions'] = array('#type' => 'actions');
  $form['actions']['save'] = array(
    '#type' => 'submit',
    '#value' => t('Save settings'),
    '#submit' => array('tome_admin_form_save_submit'),
  );
  $form['actions']['generate'] = array(
    '#type' => 'submit',
    '#value' => t('Generate static site'),
    '#submit' => array('tome_admin_form_generate_submit'),
  );

  $form['help'] = array(
    '#type' => 'markup',
    '#markup' => '<p>' . t('The first version exports the front page and published nodes that can be fetched anonymously. It saves rendered HTML using the active Backdrop theme. Assets and internal links are not yet copied or rewritten.') . '</p>',
  );

  if (!empty($form_state['storage']['tome_result'])) {
    $form['generation_report'] = tome_admin_form_generation_report($form_state['storage']['tome_result']);
  }

  return $form;
}

/**
 * Validates the configured output directory.
 */
function tome_admin_form_validate($form, &$form_state) {
  $path = trim($form_state['values']['output_directory']);
  $result = tome_prepare_output_directory($path);
  if ($result === FALSE) {
    form_set_error('output_directory', t('The output directory could not be created, is not writable, or resolves inside the Backdrop web root.'));
  }
}

/**
 * Saves Tome settings.
 */
function tome_admin_form_save_submit($form, &$form_state) {
  config('tome.settings')
    ->set('output_directory', trim($form_state['values']['output_directory']))
    ->save();
  backdrop_set_message(t('Tome settings have been saved.'));
}

/**
 * Builds a report of the most recent generation attempt.
 *
 * @param array $result
 *   The result returned by tome_generate_site().
 *
 * @return array
 *   A render array for the generation report.
 */
function tome_admin_form_generation_report($result) {
  $generated = !empty($result['generated']) ? $result['generated'] : array();
  $skipped = !empty($result['skipped']) ? $result['skipped'] : array();
  $failures = !empty($result['failures']) ? $result['failures'] : array();

  $report = array(
    '#type' => 'fieldset',
    '#title' => t('Generation report'),
    '#collapsible' => TRUE,
    '#collapsed' => FALSE,
  );

  $report['summary'] = array(
    '#type' => 'markup',
    '#markup' => '<p>' . t('Generated: @generated. Skipped: @skipped. Failed: @failed. Output directory: @directory', array(
      '@generated' => count($generated),
      '@skipped' => count($skipped),
      '@failed' => count($failures),
      '@directory' => $result['directory'],
    )) . '</p>',
  );

  $rows = array();
  foreach ($generated as $page) {
    $rows[] = array(
      check_plain(t('Generated')),
      check_plain($page['path']),
      '',
    );
  }
  foreach ($skipped as $page) {
    $rows[] = array(
      check_plain(t('Skipped')),
      check_plain($page['path']),
      check_plain($page['reason']),
    );
  }
  foreach ($failures as $page) {
    $rows[] = array(
      check_plain(t('Failed')),
      check_plain($page['path']),
      check_plain($page['reason']),
    );
  }

  $report['details'] = array(
    '#theme' => 'table',
    '#header' => array(t('Result'), t('Path'), t('Details')),
    '#rows' => $rows,
    '#empty' => t('No pages were processed.'),
  );

  return $report;
}

/**
 * Saves settings and generates the static site.
 */
function tome_admin_form_generate_submit($form, &$form_state) {
  $directory = trim($form_state['values']['output_directory']);
  config('tome.settings')->set('output_directory', $directory)->save();

  $result = tome_generate_site($directory);
  if ($result['success']) {
    $form_state['storage']['tome_result'] = $result;
    $form_state['rebuild'] = TRUE;

    $message = t('Tome finished generating the site: @generated generated, @skipped skipped, @failed failed. See the report below for details.', array(
      '@generated' => count($result['generated']),
      '@skipped' => count($result['skipped']),
      '@failed' => count($result['failures']),
    ));
    backdrop_set_message($message, empty($result['failures']) ? 'status' : 'warning');

    foreach ($result['failures'] as $failure) {
      watchdog('tome', 'Could not generate @path: @reason', array(
        '@path' => $failure['path'],
        '@reason' => $failure['reason'],
      ), WATCHDOG_WARNING);
    }
  }
  else {
    backdrop_set_message(t('Tome could not generate the site: @message', array('@message' => $result['message'])), 'error');
  }
}
